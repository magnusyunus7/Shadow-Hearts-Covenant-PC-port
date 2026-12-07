#include "gpu_replay.h"
#include <cstdlib>
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_cpu_backend.h"
#include "ps2_log.h"
#include "runtime/ps2_memory.h"
#include <array>
#include <atomic>
#include <chrono>
#include <emmintrin.h>
#include <execution>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>

// Per-frame statistics (PS2X_FRAMESTATS / PS2X_AUTODUMP, see Stubs/GS.cpp): primitives drawn.
uint32_t g_ps2xStatPrims = 0u;

namespace
{
    static constexpr uint32_t kHostFrameWidth = 640u;

    GSPrimReg decodePrimRegister(uint64_t value)
    {
        GSPrimReg prim{};
        prim.type = static_cast<GSPrimType>(value & 0x7u);
        prim.iip = ((value >> 3) & 1u) != 0u;
        prim.tme = ((value >> 4) & 1u) != 0u;
        prim.fge = ((value >> 5) & 1u) != 0u;
        prim.abe = ((value >> 6) & 1u) != 0u;
        prim.aa1 = ((value >> 7) & 1u) != 0u;
        prim.fst = ((value >> 8) & 1u) != 0u;
        prim.ctxt = ((value >> 9) & 1u) != 0u;
        prim.fix = ((value >> 10) & 1u) != 0u;
        return prim;
    }

    static inline uint64_t loadLE64(const uint8_t *p)
    {
        uint64_t v;
        std::memcpy(&v, p, 8);
        return v;
    }

    struct PackedGifPacketTag
    {
        uint64_t lo = 0u;
        uint64_t hi = 0u;
        uint32_t payloadOffset = 0u;
        uint32_t nloop = 0u;
        uint32_t nreg = 0u;
        uint8_t regs[16]{};
    };

    template <typename Visitor>
    bool visitPackedGifPacket(const uint8_t *data, uint32_t sizeBytes, Visitor &&visitor)
    {
        uint32_t offset = 0u;
        while (offset + 16u <= sizeBytes)
        {
            PackedGifPacketTag tag{};
            tag.lo = loadLE64(data + offset);
            tag.hi = loadLE64(data + offset + 8u);

            const uint8_t flg = static_cast<uint8_t>((tag.lo >> 58u) & 0x3u);
            if (flg != GIF_FMT_PACKED)
                return false;

            tag.nloop = static_cast<uint32_t>(tag.lo & 0x7FFFu);
            tag.nreg = static_cast<uint32_t>((tag.lo >> 60u) & 0xFu);
            if (tag.nreg == 0u)
                tag.nreg = 16u;

            const uint64_t payloadBytes64 =
                static_cast<uint64_t>(tag.nloop) * static_cast<uint64_t>(tag.nreg) * 16ull;
            if (payloadBytes64 > 0xFFFFFFFFull)
                return false;

            offset += 16u;
            const uint32_t payloadBytes = static_cast<uint32_t>(payloadBytes64);
            if (payloadBytes > sizeBytes - offset)
                return false;

            tag.payloadOffset = offset;
            for (uint32_t i = 0u; i < tag.nreg; ++i)
                tag.regs[i] = static_cast<uint8_t>((tag.hi >> (i * 4u)) & 0xFu);

            if (!visitor(tag))
                return false;

            offset += payloadBytes;
        }

        return offset == sizeBytes;
    }

    bool validatePackedGifPacket(const uint8_t *data, uint32_t sizeBytes)
    {
        return visitPackedGifPacket(data, sizeBytes, [](const PackedGifPacketTag &)
                                    { return true; });
    }

    std::atomic<uint32_t> s_debugGifPacketCount{0};
    std::atomic<uint32_t> s_debugGsRegisterCount{0};
    std::atomic<uint32_t> s_debugGsPackedVertexCount{0};
    std::atomic<uint32_t> s_debugGsVertexKickCount{0};
    std::atomic<uint32_t> s_debugCopyRegCount{0};
    std::atomic<uint32_t> s_debugTexaWriteCount{0};
    std::atomic<uint32_t> s_debugCvFontUploadCount{0};
    std::atomic<uint32_t> s_debugLocalCopyCount{0};
}



namespace ps2x_prof
{
    void registerCurrentThread(const char *name); // HostProfiler.cpp (PS2X_PROFILE)
}

// ---------------------------------------------------------------------------
// Speed: GS rasterisation on its own thread (PS2X_GS_THREAD=0 disables).
//
// The CPU rasteriser used ~40% of the game thread. This wrapper hands the
// order-only backend calls (Submit, LoadClut, BeginTransfer, UploadImage,
// TextureFlush, WriteVram) to a worker thread in submission order, so the EE,
// VIF and VU1 keep running while the GS draws. Every call whose result depends
// on VRAM or transfer state first waits until the worker has executed
// everything submitted before it (ReadVram, SnapshotVram, ClearFramebuffer,
// ConsumeLocalToHostBytes, Sync, Reset, Initialize), so what the guest can
// observe is unchanged. Present() reads under the backend lock exactly as before
// (Sync(Presentation) drains first), and GetTransferSnapshot() is debug-only, so
// it reports the worker's current position without waiting.
namespace
{
    class GSThreadedBackend final : public GSRasterBackend
    {
    public:
        explicit GSThreadedBackend(std::unique_ptr<GSRasterBackend> inner)
            : m_inner(std::move(inner)),
              m_cpu(dynamic_cast<GSCpuBackend *>(m_inner.get())),
              m_worker([this] { workerLoop(); })
        {
            s_active.store(this, std::memory_order_release);
        }

        static std::atomic<GSThreadedBackend *> s_active; // for ps2x_gsVsyncMark

        ~GSThreadedBackend() override
        {
            GSThreadedBackend *self = this;
            s_active.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_stop = true;
            }
            m_workCv.notify_all();
            if (m_worker.joinable())
                m_worker.join();
        }

        void Initialize(uint8_t *vram, uint32_t vramSize) override
        {
            drain();
            m_inner->Initialize(vram, vramSize);
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_vram = vram;
            m_vramSize = vramSize;
            m_hasMark = false;
            m_latestSlot = -1;
        }
        void Reset() override
        {
            drain();
            m_inner->Reset();
            publishTransfer();
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_hasMark = false;
            m_latestSlot = -1;
        }

        // Called at every VBlank start (EeScheduler) - on the game thread, or on the MTVU
        // worker once the GS work queued before that VBlank has been submitted.
        // regs: pmode, smode2, dispfb1, display1, dispfb2, display2, bgcolor.
        void PushVsyncMark(const uint64_t regs[7])
        {
            Command c;
            c.kind = Kind::VsyncMark;
            for (int i = 0; i < 7; ++i)
                c.regs[i] = regs[i];
            push(std::move(c));
        }

        static bool markPresentEnabled()
        {
            static const bool enabled = []
            {
                const char *v = std::getenv("PS2X_GS_VSYNC_PRESENT");
                return !(v && v[0] == '0');
            }();
            return enabled;
        }

        void Submit(const GSPrimitiveBatch &batch) override
        {
            Command c;
            c.kind = Kind::Submit;
            c.batch = batch;
            push(std::move(c));
        }
        void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut) override
        {
            Command c;
            c.kind = Kind::LoadClut;
            c.tex0 = tex0;
            c.texclut = texclut;
            push(std::move(c));
        }
        void BeginTransfer(const GSTransferCommand &command) override
        {
            Command c;
            c.kind = Kind::BeginTransfer;
            c.transfer = command;
            push(std::move(c));
        }
        void UploadImage(const uint8_t *data, uint32_t sizeBytes) override
        {
            Command c;
            c.kind = Kind::UploadImage;
            if (data && sizeBytes)
                c.data.assign(data, data + sizeBytes);
            push(std::move(c));
        }

        void Flush() override { m_inner->Flush(); } // no-op in the CPU backend
        void TextureFlush() override
        {
            Command c;
            c.kind = Kind::TextureFlush;
            push(std::move(c));
        }
        void Sync(GSSyncReason reason) override
        {
            // Presentation is drained inside Present(), after the display
            // registers have been sampled (see there).
            if (reason != GSSyncReason::Presentation)
                drain();
            m_inner->Sync(reason);
        }
        PresentationFrame Present(const GSPresentationRequest &request) override
        {
            // Show VRAM and the display registers exactly as they were at the
            // last guest VBlank, in drawing order: the GS thread copies VRAM
            // when it reaches the VBlank mark the game thread queued. Like a
            // synchronous GS, a frame the game is still drawing is never shown,
            // and the window thread does not wait for queued drawing.
            // PS2X_GS_VSYNC_PRESENT=0 falls back to the drain-and-read path.
            if (markPresentEnabled() && snapSlots())
            {
                int slot = -1;
                GSPresentationRequest marked = request;
                {
                    std::lock_guard<std::mutex> lock(m_markMutex);
                    slot = m_latestSlot;
                    if (slot >= 0)
                    {
                        MarkSlot &s = m_slots[slot];
                        ++s.readers;
                        marked.pmode = s.regs[0];
                        marked.smode2 = s.regs[1];
                        marked.dispfb1 = s.regs[2];
                        marked.display1 = s.regs[3];
                        marked.dispfb2 = s.regs[4];
                        marked.display2 = s.regs[5];
                        marked.bgcolor = s.regs[6];
                        marked.refreshUnderLock = nullptr;
                        marked.refreshUser = nullptr;
                        if (!s.ready)
                        {
                            s.present.Initialize(s.vram.data(), static_cast<uint32_t>(s.vram.size()));
                            s.ready = true;
                        }
                    }
                }
                if (slot >= 0)
                {
                    PresentationFrame frame;
                    try
                    {
                        frame = m_slots[slot].present.Present(marked);
                    }
                    catch (...)
                    {
                        std::lock_guard<std::mutex> lock(m_markMutex);
                        --m_slots[slot].readers;
                        m_slotCv.notify_all();
                        throw;
                    }
                    {
                        std::lock_guard<std::mutex> lock(m_markMutex);
                        --m_slots[slot].readers;
                    }
                    m_slotCv.notify_all();
                    return frame;
                }
            }
            else if (markPresentEnabled())
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_hasMark)
                {
                    GSPresentationRequest marked = request;
                    marked.pmode = m_markRegs[0];
                    marked.smode2 = m_markRegs[1];
                    marked.dispfb1 = m_markRegs[2];
                    marked.display1 = m_markRegs[3];
                    marked.dispfb2 = m_markRegs[4];
                    marked.display2 = m_markRegs[5];
                    marked.bgcolor = m_markRegs[6];
                    marked.refreshUnderLock = nullptr;
                    marked.refreshUser = nullptr;
                    if (!m_presentBackendReady)
                    {
                        m_presentBackend.Initialize(m_markVram.data(), static_cast<uint32_t>(m_markVram.size()));
                        m_presentBackendReady = true;
                    }
                    return m_presentBackend.Present(marked);
                }
            }
            // Sample the display registers first, then wait for every draw
            // submitted up to now. The buffer they point at was finished
            // (in submission order) before the guest flipped to it, so it is
            // complete after the drain, even if the guest flips again
            // meanwhile. Re-reading the registers after the drain (what the
            // synchronous backend does under its lock) could pick up a newer
            // flip whose drawing is still queued.
            GSPresentationRequest sampled = request;
            if (sampled.refreshUnderLock)
            {
                sampled.refreshUnderLock(sampled.refreshUser, sampled);
                sampled.refreshUnderLock = nullptr;
                sampled.refreshUser = nullptr;
            }
            drain();
            return m_inner->Present(sampled);
        }

        bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override
        {
            drain();
            return m_inner->ClearFramebuffer(context, rgba);
        }
        uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) override
        {
            drain();
            const uint32_t consumed = m_inner->ConsumeLocalToHostBytes(dst, maxBytes);
            publishTransfer();
            return consumed;
        }

        uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override
        {
            drain();
            return m_inner->ReadVram(psm, base, bw, x, y);
        }
        void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override
        {
            Command c;
            c.kind = Kind::WriteVram;
            c.psm = psm;
            c.base = base;
            c.bw = bw;
            c.x = x;
            c.y = y;
            c.value = value;
            push(std::move(c));
        }
        void SnapshotVram(std::vector<uint8_t> &out) const override
        {
            drain();
            m_inner->SnapshotVram(out);
        }
        GSTransferSnapshot GetTransferSnapshot() const override
        {
            // Debug-only (GS history). Reading the backend here took its raster lock,
            // which the GS thread holds for a whole parallel run of draws: the game
            // thread waited there for ~14% of its time in the Domremy profile. The GS
            // thread now publishes the transfer state after each transfer command.
            static const bool cached = []
            {
                const char *v = std::getenv("PS2X_GS_TRANSFER_CACHE");
                return !(v && v[0] == '0');
            }();
            if (cached)
            {
                std::lock_guard<std::mutex> lock(m_transferCacheMutex);
                return m_transferCache;
            }
            return m_inner->GetTransferSnapshot();
        }

    private:
        enum class Kind : uint8_t
        {
            Submit,
            LoadClut,
            BeginTransfer,
            UploadImage,
            TextureFlush,
            WriteVram,
            VsyncMark
        };
        struct Command
        {
            Kind kind = Kind::Submit;
            GSPrimitiveBatch batch{};
            GSTex0Reg tex0{};
            GSTexClutReg texclut{};
            GSTransferCommand transfer{};
            std::vector<uint8_t> data;
            uint32_t psm = 0, base = 0, bw = 0, x = 0, y = 0, value = 0;
            uint64_t regs[7]{};
        };

        // Bounded queue: the producer waits when the worker is this far behind.
        // Kept short: Present() on the window thread waits for everything
        // queued, and a deep queue (16384 at first) froze the window for
        // seconds ("not responding"). PS2X_GS_QUEUE overrides it.
        static size_t maxQueued()
        {
            static const size_t n = []
            {
                const char *v = std::getenv("PS2X_GS_QUEUE");
                if (v && *v)
                {
                    const unsigned long long q = std::strtoull(v, nullptr, 0);
                    return static_cast<size_t>(q < 16ull ? 16ull : q);
                }
                return static_cast<size_t>(256u);
            }();
            return n;
        }

        void push(Command &&c)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_spaceCv.wait(lock, [this] { return m_queue.size() < maxQueued(); });
            m_queue.push_back(std::move(c));
            ++m_submitted;
            if (m_queue.size() == 1u)
                m_workCv.notify_one();
        }

        void drain() const
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            const uint64_t target = m_submitted;
            m_doneCv.wait(lock, [this, target] { return m_completed >= target; });
        }

        static bool snapSlots()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_SLOTS");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-snap] VBlank snapshots: %s\n",
                             enabled ? "3 buffers, the GS thread never waits for the window (PS2X_GS_SNAP_SLOTS=0 = one buffer)"
                                     : "one buffer (PS2X_GS_SNAP_SLOTS=0)");
                return enabled;
            }();
            return on;
        }
        static bool snapParallel()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_PAR");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        static void copyVram(uint8_t *dst, const uint8_t *src, size_t size)
        {
            constexpr size_t kChunks = 16;
            if (!snapParallel() || size % (kChunks * 64u) != 0u)
            {
                std::memcpy(dst, src, size);
                return;
            }
            static const std::array<size_t, kChunks> chunks = []
            {
                std::array<size_t, kChunks> a{};
                for (size_t i = 0; i < kChunks; ++i)
                    a[i] = i;
                return a;
            }();
            const size_t part = size / kChunks;
            std::for_each(std::execution::par, chunks.begin(), chunks.end(),
                          [&](size_t i) { std::memcpy(dst + i * part, src + i * part, part); });
        }

        void takeVsyncSnapshotSlots(const Command &c)
        {
            const auto t0 = std::chrono::steady_clock::now();
            int target = -1;
            uint32_t size = 0;
            const uint8_t *vram = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_markMutex);
                if (!m_vram || m_vramSize == 0u)
                    return;
                size = m_vramSize;
                vram = m_vram;
                // Three slots, at most one newest and (normally) one being shown: one is free.
                m_slotCv.wait(lock, [&] {
                    for (int i = 0; i < 3; ++i)
                        if (i != m_latestSlot && m_slots[i].readers == 0u)
                            return true;
                    return false;
                });
                for (int i = 0; i < 3 && target < 0; ++i)
                    if (i != m_latestSlot && m_slots[i].readers == 0u)
                        target = i;
                MarkSlot &s = m_slots[target];
                if (s.vram.size() != size)
                {
                    s.vram.assign(size, 0u);
                    s.ready = false;
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            MarkSlot &s = m_slots[target];
            {
                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                copyVram(s.vram.data(), vram, size);
            }
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(s.regs));
            const auto t2 = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_vram && m_vramSize == size)
                {
                    m_latestSlot = target;
                    m_hasMark = true;
                }
            }
            ++m_snapCount;
            m_snapLockSec += std::chrono::duration<double>(t1 - t0).count();
            m_snapCopySec += std::chrono::duration<double>(t2 - t1).count();
        }

        void takeVsyncSnapshot(const Command &c)
        {
            if (!markPresentEnabled() || !m_cpu)
                return;
            if (snapSlots())
            {
                takeVsyncSnapshotSlots(c);
                return;
            }
            const auto t0 = std::chrono::steady_clock::now();
            struct Count
            {
                GSThreadedBackend *self;
                std::chrono::steady_clock::time_point t0;
                ~Count()
                {
                    ++self->m_snapCount;
                    self->m_snapCopySec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                }
            } count{this, t0};
            std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
            std::lock_guard<std::mutex> lock(m_markMutex);
            if (!m_vram || m_vramSize == 0u)
                return;
            if (m_markVram.size() != m_vramSize)
            {
                m_markVram.assign(m_vramSize, 0u);
                m_presentBackendReady = false;
            }
            std::memcpy(m_markVram.data(), m_vram, m_vramSize);
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(m_markRegs));
            m_hasMark = true;
        }

        // Called without the raster lock held (the backend takes it itself).
        void publishTransfer()
        {
            const GSTransferSnapshot snapshot = m_inner->GetTransferSnapshot();
            std::lock_guard<std::mutex> lock(m_transferCacheMutex);
            m_transferCache = snapshot;
        }

        void execute(Command &c)
        {
            switch (c.kind)
            {
            case Kind::Submit:
                m_inner->Submit(c.batch);
                break;
            case Kind::LoadClut:
                m_inner->LoadClut(c.tex0, c.texclut);
                break;
            case Kind::BeginTransfer:
                m_inner->BeginTransfer(c.transfer);
                publishTransfer();
                break;
            case Kind::UploadImage:
                m_inner->UploadImage(c.data.empty() ? nullptr : c.data.data(), static_cast<uint32_t>(c.data.size()));
                publishTransfer();
                break;
            case Kind::TextureFlush:
                m_inner->TextureFlush();
                break;
            case Kind::WriteVram:
                m_inner->WriteVram(c.psm, c.base, c.bw, c.x, c.y, c.value);
                break;
            case Kind::VsyncMark:
                takeVsyncSnapshot(c);
                break;
            }
        }

        // ---- parallel rasterisation -------------------------------------
        // Consecutive draws are split across PS2X_GS_WORKERS threads by 16-row
        // screen bands; each thread runs the draws in submission order, so
        // every pixel sees the same sequence of writes as on one thread. A run
        // of draws ends (all threads join) before any non-draw command, when
        // the render target (FRAME/ZBUF) changes, and before a draw whose
        // texture pages may have been drawn to earlier in the run, so
        // render-to-texture always reads finished data. Each thread has its
        // own texture page cache, invalidated at the start of every run.
        static uint32_t workerCount()
        {
            static const uint32_t n = []
            {
                if (const char *v = std::getenv("PS2X_GS_WORKERS"); v && *v)
                {
                    const unsigned long n = std::strtoul(v, nullptr, 0);
                    return static_cast<uint32_t>(std::clamp<unsigned long>(n, 1ul, 16ul));
                }
                const unsigned hw = std::thread::hardware_concurrency();
                // Leave room for the game thread and the window thread.
                return static_cast<uint32_t>(std::clamp<int>(static_cast<int>(hw) - 2, 1, 4));
            }();
            return n;
        }

        using PageMask = std::array<uint64_t, 8>;

        struct PagePlan
        {
            PageMask dirty{};   // 8 KB VRAM pages drawn to in the current run (any format)
            PageMask dirty32{}; // ... of those, pages written with all 32 bits (not CT24/Z24)
            bool hasTarget = false;
            uint64_t frameKey = 0;
            uint64_t zbufKey = 0;
        };

        // Page ranges can wrap at the end of VRAM. Visit one mask word at
        // a time, keeping the same inclusive start and exclusive end.
        template<typename Visit>
        static bool visitPageRange(uint32_t firstPage, uint32_t count, Visit visit)
        {
            firstPage &= 511u;
            count = std::min(count, 512u);
            while (count != 0u)
            {
                const uint32_t bit = firstPage & 63u;
                const uint32_t width = std::min(count, 64u - bit);
                const uint64_t mask = (~uint64_t{0} >> (64u - width)) << bit;
                if (visit(firstPage >> 6u, mask))
                    return true;
                firstPage = (firstPage + width) & 511u;
                count -= width;
            }
            return false;
        }

        static void markPages(PageMask &set, uint32_t firstPage, uint32_t count)
        {
            visitPageRange(firstPage, count, [&](uint32_t word, uint64_t mask) {
                set[word] |= mask;
                return false;
            });
        }

        static bool anyPages(const PageMask &set, uint32_t firstPage, uint32_t count)
        {
            return visitPageRange(firstPage, count, [&](uint32_t word, uint64_t mask) {
                return (set[word] & mask) != 0;
            });
        }

        // Page size (pixels) of a pixel storage format: 8 KB pages of
        // 64x32 (32-bit and the H formats, which live in 32-bit pages), 64x64
        // (16-bit), 128x64 (8-bit) and 128x128 (4-bit).
        static void pageSize(uint32_t psm, uint32_t &w, uint32_t &h)
        {
            switch (psm)
            {
            case GS_PSM_CT16: case GS_PSM_CT16S: case GS_PSM_Z16: case GS_PSM_Z16S:
                w = 64u; h = 64u; break;
            case GS_PSM_T8:
                w = 128u; h = 64u; break;
            case GS_PSM_T4:
                w = 128u; h = 128u; break;
            default:
                w = 64u; h = 32u; break;
            }
        }

        // The Z buffer is read for ZTST GEQUAL/GREATER and written unless ZMSK
        // (same conditions as GSCpuBackend::WritePixel). Otherwise its memory is
        // untouched, and games often keep textures there.
        static bool touchesZ(const GSContext &ctx)
        {
            const uint32_t ztst = static_cast<uint32_t>((ctx.test >> 17) & 3u);
            return !ctx.zbuf.zmask || ztst >= 2u;
        }

        // Pages covered by rows 0..lastRow of a buffer bw*64 pixels wide
        // starting on a page boundary (FBP/ZBP are page addresses; texture
        // callers add a page for block-aligned TBP0).
        static uint32_t bufferPageCount(uint32_t psm, uint32_t bw, uint32_t lastRow)
        {
            uint32_t pw = 64u, ph = 32u;
            pageSize(psm, pw, ph);
            const uint32_t widthPx = std::max<uint32_t>(bw, 1u) * 64u;
            const uint32_t pagesWide = (widthPx + pw - 1u) / pw;
            return pagesWide * (lastRow / ph + 1u);
        }

        // Non-zero if this draw must not join the current run:
        // 1 = its render target overlaps memory drawn in the run, 2 = its texture does.
        static int needsJoin(const PagePlan &plan, const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            const uint64_t frameKey = (static_cast<uint64_t>(ctx.frame.fbp) << 24) | (static_cast<uint64_t>(ctx.frame.fbw) << 8) | ctx.frame.psm;
            const uint64_t zbufKey = (static_cast<uint64_t>(ctx.zbuf.zbp) << 8) | ctx.zbuf.psm;
            if (plan.hasTarget && (frameKey != plan.frameKey || zbufKey != plan.zbufKey))
            {
                // A different render target can join the run when its memory
                // is disjoint from everything drawn in the run so far.
                const uint32_t lastRow = static_cast<uint32_t>(std::max<int>(ctx.scissor.y1, 0));
                if (anyPages(plan.dirty, ctx.frame.fbp, bufferPageCount(ctx.frame.psm, ctx.frame.fbw, lastRow)) ||
                    (touchesZ(ctx) && anyPages(plan.dirty, ctx.zbuf.zbp, bufferPageCount(ctx.zbuf.psm, ctx.frame.fbw, lastRow))))
                    return 1;
            }
            if (b.state.prim.tme)
            {
                const auto &tex = ctx.tex0;
                const uint64_t clamp = ctx.clamp;
                uint32_t height = 1u << std::min<uint32_t>(tex.th, 10u);
                const uint32_t wrapV = static_cast<uint32_t>((clamp >> 2) & 3u);
                const uint32_t minV = static_cast<uint32_t>((clamp >> 24) & 0x3FFu);
                const uint32_t maxV = static_cast<uint32_t>((clamp >> 34) & 0x3FFu);
                if (wrapV == 2u)
                    height = std::max(height, maxV + 1u);
                else if (wrapV == 3u)
                    height = std::max(height, (minV | maxV) + 1u);
                const uint32_t width = 1u << std::min<uint32_t>(tex.tw, 10u);
                const uint32_t bw = std::max<uint32_t>(tex.tbw, (width + 63u) / 64u);
                // tbp0 is in 256-byte blocks (32 per page) and need not be page aligned.
                const uint32_t count = bufferPageCount(tex.psm, bw, height - 1u) + 1u;
                // T8H/T4HL/T4HH textures read only bits 24..31 of 32-bit pages.
                // CT24/Z24 targets never change those bits (RMW keeps the top
                // byte, as on the GS), so only fully written pages conflict.
                // Games keep 8-bit textures in the alpha byte of a 24-bit frame
                // buffer this way.
                const bool highBitsOnly = tex.psm == GS_PSM_T8H || tex.psm == GS_PSM_T4HL || tex.psm == GS_PSM_T4HH;
                if (anyPages(highBitsOnly ? plan.dirty32 : plan.dirty, static_cast<uint32_t>(tex.tbp0) >> 5, count))
                    return 2;
            }
            return 0;
        }

        // CLUT source pages (CBP is a block address; CSM2 reads row COV).
        static bool clutSourceDirty(const PagePlan &plan, const Command &c)
        {
            uint32_t count = 2u;
            if (c.tex0.csm != 0u)
                count = bufferPageCount(c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cov) + 1u;
            return anyPages(plan.dirty, static_cast<uint32_t>(c.tex0.cbp) >> 5, count);
        }

        static void addToPlan(PagePlan &plan, const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            plan.hasTarget = true;
            plan.frameKey = (static_cast<uint64_t>(ctx.frame.fbp) << 24) | (static_cast<uint64_t>(ctx.frame.fbw) << 8) | ctx.frame.psm;
            plan.zbufKey = (static_cast<uint64_t>(ctx.zbuf.zbp) << 8) | ctx.zbuf.psm;
            const uint32_t lastRow = static_cast<uint32_t>(std::max<int>(ctx.scissor.y1, 0));
            const uint32_t framePages = bufferPageCount(ctx.frame.psm, ctx.frame.fbw, lastRow);
            markPages(plan.dirty, ctx.frame.fbp, framePages);
            if (ctx.frame.psm != GS_PSM_CT24)
                markPages(plan.dirty32, ctx.frame.fbp, framePages);
            if (touchesZ(ctx))
            {
                const uint32_t zPages = bufferPageCount(ctx.zbuf.psm, ctx.frame.fbw, lastRow);
                markPages(plan.dirty, ctx.zbuf.zbp, zPages);
                if (ctx.zbuf.psm != GS_PSM_Z24)
                    markPages(plan.dirty32, ctx.zbuf.zbp, zPages);
            }
        }

        // A draw that samples from its own render target: rows drawn by other
        // threads could be read mid-draw, so it is drawn on one thread.
        static bool samplesOwnTarget(const GSPrimitiveBatch &b)
        {
            if (!b.state.prim.tme)
                return false;
            PagePlan own;
            addToPlan(own, b);
            own.hasTarget = false; // test the texture footprint only
            return needsJoin(own, b) != 0;
        }

        void startHelpers()
        {
            const uint32_t n = workerCount();
            m_textureCaches = std::make_unique<GSMem::TexturePageCache[]>(n);
            // The helpers must start from the generation before any job is
            // posted, or a job posted before a helper first runs is missed.
            const uint64_t initialGeneration = m_jobGeneration.load(std::memory_order_acquire);
            for (uint32_t k = 1; k < n; ++k)
                m_helpers.emplace_back([this, k, n, initialGeneration] { helperLoop(k, n, initialGeneration); });
        }

        void stopHelpers()
        {
            m_helpersStop.store(true, std::memory_order_release);
            m_jobGeneration.fetch_add(1u, std::memory_order_acq_rel);
            m_jobGeneration.notify_all();
            for (std::thread &t : m_helpers)
                if (t.joinable())
                    t.join();
            m_helpers.clear();
        }

        void drawJob(uint32_t k, uint32_t n)
        {
            for (const RunDraw &d : m_run)
                m_cpu->DrawRowsUnlocked(*d.batch, k, n, &m_textureCaches[k], m_runCluts[d.clut].data());
        }

        void helperLoop(uint32_t k, uint32_t n, uint64_t seen)
        {
            ps2x_prof::registerCurrentThread("gshelper");
            for (;;)
            {
                uint64_t gen = m_jobGeneration.load(std::memory_order_acquire);
                for (int spin = 0; gen == seen && spin < 128; ++spin)
                {
                    _mm_pause();
                    gen = m_jobGeneration.load(std::memory_order_acquire);
                }
                while (gen == seen)
                {
                    m_jobGeneration.wait(seen, std::memory_order_acquire);
                    gen = m_jobGeneration.load(std::memory_order_acquire);
                }
                seen = gen;
                if (m_helpersStop.load(std::memory_order_acquire))
                    return;
                try
                {
                    drawJob(k, n);
                }
                catch (...)
                {
                }
                if (m_jobRemaining.fetch_sub(1u, std::memory_order_acq_rel) == 1u)
                    m_jobRemaining.notify_one();
            }
        }

        struct RunDraw;

        static bool isSmallRasterRun(const std::vector<RunDraw>& run)
        {
            static const uint32_t pixelLimit = [] {
                const char* value = std::getenv("PS2X_GS_SMALL_RUN_PIXELS");
                return value ? static_cast<uint32_t>(std::strtoul(value, nullptr, 10)) : 0u;
            }();
            if (pixelLimit == 0 || run.size() > 16)
                return false;
            float estimatedPixels = 0.0f;
            for (const auto& draw : run)
            {
                const auto& b = *draw.batch;
                float minX = b.vertices[0].x, maxX = minX;
                float minY = b.vertices[0].y, maxY = minY;
                for (uint32_t i = 1; i < b.vertexCount; ++i)
                {
                    minX = std::min(minX, b.vertices[i].x);
                    maxX = std::max(maxX, b.vertices[i].x);
                    minY = std::min(minY, b.vertices[i].y);
                    maxY = std::max(maxY, b.vertices[i].y);
                }
                estimatedPixels += (maxX - minX + 1.0f) * (maxY - minY + 1.0f);
                if (estimatedPixels > pixelLimit)
                    return false;
            }
            return true;
        }

        // Draws m_run and waits for any helper threads before returning.
        void flushRun()
        {
            if (m_run.empty())
                return;
            const bool small = isSmallRasterRun(m_run);
            const uint32_t n = small ? 1u : workerCount();
            m_stats.smallRuns += small;
            {
                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                for (uint32_t k = 0; k < n; ++k)
                    m_textureCaches[k].Invalidate();
                if (n > 1u)
                {
                    m_jobRemaining.store(n - 1u, std::memory_order_release);
                    m_jobGeneration.fetch_add(1u, std::memory_order_acq_rel);
                    m_jobGeneration.notify_all();
                }
                try
                {
                    drawJob(0u, n);
                }
                catch (...)
                {
                }
                if (n > 1u)
                {
                    uint32_t left = m_jobRemaining.load(std::memory_order_acquire);
                    for (int spin = 0; left != 0u && spin < 1280; ++spin)
                    {
                        _mm_pause();
                        left = m_jobRemaining.load(std::memory_order_acquire);
                    }
                    while (left != 0u)
                    {
                        m_jobRemaining.wait(left, std::memory_order_acquire);
                        left = m_jobRemaining.load(std::memory_order_acquire);
                    }
                }
            }
            ++m_stats.runs;
            m_run.clear();
            m_runCluts.clear();
            m_plan = {};
        }

        // PS2X_GS_PARSTATS=1: every ~10 s, how draws were split.
        struct ParStats
        {
            uint64_t smallRuns = 0;
            uint64_t runs = 0, parallelDraws = 0, serialOwnTarget = 0;
            uint64_t joinTarget = 0, joinTexture = 0, joinCommand = 0, joinFull = 0;
            uint64_t joinByKind[8]{};
            uint64_t overlapped = 0;       // async: commands run while draws were queued
            uint64_t deferredBatches = 0;  // async: batch ends that did not wait for the helpers
            uint64_t fenceByReason[8]{};   // async: see kFence*
            double fenceSec[8]{};          // async: GS thread time waiting per fence reason
            double ringSec = 0, gpuSec = 0, uploadSec = 0, serialSec = 0, clutSec = 0, idleSec = 0, busySec = 0;
        };
        static constexpr int kFenceDraw = 0, kFenceTarget = 1, kFenceCommand = 2, kFenceUnknown = 3,
                             kFenceGpu = 4, kFenceBatchEnd = 5;
        ParStats m_stats;
        std::chrono::steady_clock::time_point m_statsLast = std::chrono::steady_clock::now();

        void maybePrintStats(bool force = false)
        {
            static const bool enabled = std::getenv("PS2X_GS_PARSTATS") != nullptr;
            if (!enabled)
                return;
            const auto now = std::chrono::steady_clock::now();
            if (!force && now - m_statsLast < std::chrono::seconds(10))
                return;
            m_statsLast = now;
            std::cerr << "[gs:par] workers=" << workerCount()
                      << " runs=" << m_stats.runs
                      << " parallelDraws=" << m_stats.parallelDraws
                      << " serialOwnTarget=" << m_stats.serialOwnTarget
                      << " joins: target=" << m_stats.joinTarget
                      << " texture=" << m_stats.joinTexture
                      << " small=" << m_stats.smallRuns
                      << " command=" << m_stats.joinCommand
                      << " full=" << m_stats.joinFull
                      << " byKind(clut,xfer,upload,texflush,writevram,vsync)="
                      << m_stats.joinByKind[1] << "," << m_stats.joinByKind[2] << "," << m_stats.joinByKind[3] << ","
                      << m_stats.joinByKind[4] << "," << m_stats.joinByKind[5] << "," << m_stats.joinByKind[6]
                      << " async: overlapped=" << m_stats.overlapped << " deferred=" << m_stats.deferredBatches
                      << " fences(draw,target,command,unknown,gpu,batch)=" << m_stats.fenceByReason[0] << ","
                      << m_stats.fenceByReason[1] << "," << m_stats.fenceByReason[2] << "," << m_stats.fenceByReason[3] << ","
                      << m_stats.fenceByReason[4] << "," << m_stats.fenceByReason[5]
                      << " ms: fence(draw,target,command,unknown,gpu,batch)=" << int(m_stats.fenceSec[0] * 1000) << "," << int(m_stats.fenceSec[1] * 1000) << ","
                      << int(m_stats.fenceSec[2] * 1000) << "," << int(m_stats.fenceSec[3] * 1000) << "," << int(m_stats.fenceSec[4] * 1000) << ","
                      << int(m_stats.fenceSec[5] * 1000) << " ring=" << int(m_stats.ringSec * 1000) << " gpu=" << int(m_stats.gpuSec * 1000)
                      << " upload=" << int(m_stats.uploadSec * 1000) << " serial=" << int(m_stats.serialSec * 1000) << " clut=" << int(m_stats.clutSec * 1000)
                      << " batchwait=" << int(m_stats.idleSec * 1000) << " batchwork=" << int(m_stats.busySec * 1000)
                      << " snap=" << m_snapCount << "/" << int(m_snapCopySec * 1000) << "/" << int(m_snapLockSec * 1000) << std::endl;
            m_stats = {};
            m_snapCount = 0;
            m_snapCopySec = m_snapLockSec = 0;
        }

        // ---- asynchronous runs (PS2X_GS_ASYNC, on unless =0) ---------------
        // The synchronous path above makes the GS thread draw one band of every
        // run itself and wait for the slowest helper before it can upload a
        // texture, load a CLUT or submit GPU sprites, so in busy battle frames
        // the GS thread was the bottleneck while the helpers sat ~70% idle.
        // Here all PS2X_GS_WORKERS bands are drawn by helper threads. The GS
        // thread posts each run to a ring and carries on; helper k draws band k
        // of every run in posting order, so each pixel still sees its writes in
        // submission order. The GS thread waits for the helpers (a fence) only
        // when the next piece of work touches VRAM pages that queued draws read
        // or write:
        //  * a draw that reads (as a texture) pages written since the last
        //    fence, writes pages read as textures since then, or writes pages
        //    drawn since then through a different FRAME/ZBUF layout;
        //  * a command the GS thread runs itself (upload, CLUT load, GPU
        //    sprites, a draw that samples its own target) whose pages overlap
        //    anything queued; commands with unknown footprint (VRAM writes,
        //    local copies, VBlank snapshots) and the end of every command batch
        //    always fence.
        // Pages are 8 KB; textures in T8H/T4HL/T4HH read only the top byte of
        // 32-bit pages and so conflict only with writes that change it.
        static bool asyncEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_ASYNC");
                const bool enabled = !(v && v[0] == '0');
                std::cerr << "[gs:async] " << (enabled ? "on: helpers draw every band, GS thread waits only on page conflicts"
                                                       : "off (PS2X_GS_ASYNC=0)") << std::endl;
                return enabled;
            }();
            return on;
        }

        static bool deferBatchFence()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_ASYNC_DEFER");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        static int helperSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 256;
            }();
            return n;
        }

        static constexpr uint32_t kStrips = 32;

        struct Footprint
        {
            PageMask w{};     // pages written (any bits)
            PageMask w32{};   // ... of those, pages whose top byte (bits 24..31) is written
            PageMask rFull{}; // pages read in full
            PageMask rHigh{}; // pages read only in the top byte (T8H/T4HL/T4HH)
        };

        static void orInto(PageMask &d, const PageMask &s)
        {
            for (size_t i = 0; i < d.size(); ++i)
                d[i] |= s[i];
        }
        static bool overlaps(const PageMask &a, const PageMask &b)
        {
            for (size_t i = 0; i < a.size(); ++i)
                if (a[i] & b[i])
                    return true;
            return false;
        }

        // Texture pages of a draw, the same range needsJoin() tests.
        static void textureRange(const GSPrimitiveBatch &b, uint32_t &first, uint32_t &count, bool &highBitsOnly)
        {
            const auto &ctx = b.state.context;
            const auto &tex = ctx.tex0;
            const uint64_t clamp = ctx.clamp;
            uint32_t height = 1u << std::min<uint32_t>(tex.th, 10u);
            const uint32_t wrapV = static_cast<uint32_t>((clamp >> 2) & 3u);
            const uint32_t minV = static_cast<uint32_t>((clamp >> 24) & 0x3FFu);
            const uint32_t maxV = static_cast<uint32_t>((clamp >> 34) & 0x3FFu);
            if (wrapV == 2u)
                height = std::max(height, maxV + 1u);
            else if (wrapV == 3u)
                height = std::max(height, (minV | maxV) + 1u);
            const uint32_t width = 1u << std::min<uint32_t>(tex.tw, 10u);
            const uint32_t bw = std::max<uint32_t>(tex.tbw, (width + 63u) / 64u);
            count = bufferPageCount(tex.psm, bw, height - 1u) + 1u;
            first = static_cast<uint32_t>(tex.tbp0) >> 5;
            highBitsOnly = tex.psm == GS_PSM_T8H || tex.psm == GS_PSM_T4HL || tex.psm == GS_PSM_T4HH;
        }

        static void drawFootprint(const GSPrimitiveBatch &b, Footprint &f)
        {
            PagePlan p;
            addToPlan(p, b);
            f.w = p.dirty;
            f.w32 = p.dirty32;
            if (b.state.prim.tme)
            {
                uint32_t first = 0, count = 0;
                bool high = false;
                textureRange(b, first, count, high);
                markPages(high ? f.rHigh : f.rFull, first, count);
            }
        }

        static uint64_t frameKeyOf(const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            return (static_cast<uint64_t>(ctx.frame.fbp) << 24) | (static_cast<uint64_t>(ctx.frame.fbw) << 8) | ctx.frame.psm;
        }
        static uint64_t zbufKeyOf(const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            return (static_cast<uint64_t>(ctx.zbuf.zbp) << 8) | ctx.zbuf.psm;
        }

        // f reads what queued draws write, or writes what they read.
        bool crossesQueued(const Footprint &f) const
        {
            return overlaps(f.rFull, m_q.w) || overlaps(f.rHigh, m_q.w32) ||
                   overlaps(f.w, m_q.rFull) || overlaps(f.w32, m_q.rHigh);
        }
        // A command the GS thread runs itself must not touch queued pages at all.
        bool commandConflicts(const Footprint &f) const
        {
            return crossesQueued(f) || overlaps(f.w, m_q.w);
        }

        // claude-gsasync2: band height as in the CPU backend (PS2X_GS_BAND_SHIFT, default 2,
        // or 4 with PS2X_GS_FASTRAST=0), so strip s is exactly the rows DrawRowsUnlocked(s, kStrips)
        // draws.
        static int asyncBandShift()
        {
            static const int shift = [] {
                const char *f = std::getenv("PS2X_GS_FASTRAST");
                const int def = (f && f[0] == '0') ? 4 : 2;
                const char *v = std::getenv("PS2X_GS_BAND_SHIFT");
                const int s = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : def;
                return s < 0 ? 0 : s > 8 ? 8 : s;
            }();
            return shift;
        }

        // Row strips: strip s holds the bands with (y >> asyncBandShift()) % kStrips == s.
        // Helpers pick any strip with queued runs (one helper per strip at a
        // time, runs in posting order), so a busy part of the screen no longer
        // holds up a fixed helper while the others sleep.
        static uint32_t stripMaskOf(const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            const int sy0 = ctx.scissor.y0, sy1 = ctx.scissor.y1;
            if (sy1 < sy0 || b.vertexCount == 0u)
                return ~0u;
            double lo = b.vertices[0].y, hi = lo;
            for (uint32_t i = 1; i < b.vertexCount && i < b.vertices.size(); ++i)
            {
                lo = std::min<double>(lo, b.vertices[i].y);
                hi = std::max<double>(hi, b.vertices[i].y);
            }
            if (!(lo == lo) || !(hi == hi) || lo < -1.0e6 || hi > 1.0e6)
                return ~0u;
            const double ofy = static_cast<double>(ctx.xyoffset.ofy >> 4);
            // One row of margin either way: every primitive type rounds within that.
            long long minY = static_cast<long long>(std::floor(lo - ofy)) - 1;
            long long maxY = static_cast<long long>(std::ceil(hi - ofy)) + 1;
            minY = std::clamp<long long>(minY, sy0, sy1);
            maxY = std::clamp<long long>(maxY, sy0, sy1);
            const int shift = asyncBandShift();
            const long long s0 = minY >> shift, s1 = maxY >> shift;
            if (s1 - s0 >= static_cast<long long>(kStrips) - 1)
                return ~0u;
            uint32_t mask = 0;
            for (long long s = s0; s <= s1; ++s)
                mask |= 1u << static_cast<uint32_t>(s & (kStrips - 1));
            return mask;
        }

        void startAsyncHelpers()
        {
            const uint32_t n = workerCount();
            m_textureCaches = std::make_unique<GSMem::TexturePageCache[]>(n);
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                m_stripDone[s].store(0u, std::memory_order_relaxed);
                m_stripBusy[s].store(false, std::memory_order_relaxed);
            }
            for (uint32_t k = 0; k < n; ++k)
                m_helpers.emplace_back([this, k, n] { asyncHelperLoop(k, n); });
        }

        // Draws every queued run of strip s; the caller owns the strip.
        void drawStrip(uint32_t s, GSMem::TexturePageCache &cache)
        {
            uint64_t r = m_stripDone[s].load(std::memory_order_acquire);
            for (;;)
            {
                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                if (r >= posted)
                    return;
                const PostedRun &run = m_ring[r % kRingSize];
                const uint32_t bit = 1u << s;
                if (run.stripUnion & bit)
                {
                    // Texture pages may have changed between runs (uploads).
                    cache.Invalidate();
                    try
                    {
                        for (const RunDraw &d : run.draws)
                            if (d.strips & bit)
                                m_cpu->DrawRowsUnlocked(*d.batch, s, kStrips, &cache, run.cluts[d.clut].data());
                    }
                    catch (...)
                    {
                    }
                }
                ++r;
                m_stripDone[s].store(r, std::memory_order_seq_cst);
                if (m_fenceWaiting.load(std::memory_order_seq_cst))
                    m_stripDone[s].notify_all();
            }
        }

        void asyncHelperLoop(uint32_t k, uint32_t n)
        {
            ps2x_prof::registerCurrentThread("gshelper");
            GSMem::TexturePageCache &cache = m_textureCaches[k];
            const uint32_t first = (k * kStrips) / std::max<uint32_t>(n, 1u);
            for (;;)
            {
                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                bool pending = false;
                for (uint32_t i = 0; i < kStrips; ++i)
                {
                    const uint32_t s = (first + i) & (kStrips - 1);
                    while (m_stripDone[s].load(std::memory_order_acquire) < m_posted.load(std::memory_order_acquire))
                    {
                        bool expected = false;
                        if (!m_stripBusy[s].compare_exchange_strong(expected, true, std::memory_order_acq_rel))
                            break; // another helper has it, and re-checks after letting go
                        drawStrip(s, cache);
                        m_stripBusy[s].store(false, std::memory_order_seq_cst);
                        pending = true;
                    }
                }
                if (pending)
                    continue;
                if (m_asyncStop.load(std::memory_order_acquire))
                    return;
                uint64_t now = m_posted.load(std::memory_order_acquire);
                for (int spin = 0, limit = helperSpin(); now == posted && spin < limit; ++spin)
                {
                    _mm_pause();
                    now = m_posted.load(std::memory_order_acquire);
                }
                if (now == posted)
                    m_posted.wait(posted, std::memory_order_acquire);
            }
        }

        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                uint64_t v = m_stripDone[s].load(std::memory_order_acquire);
                for (int spin = 0; v < target && spin < 4096; ++spin)
                {
                    _mm_pause();
                    v = m_stripDone[s].load(std::memory_order_acquire);
                }
                if (v >= target)
                    continue;
                m_fenceWaiting.store(true, std::memory_order_seq_cst);
                v = m_stripDone[s].load(std::memory_order_seq_cst);
                while (v < target)
                {
                    m_stripDone[s].wait(v, std::memory_order_seq_cst);
                    v = m_stripDone[s].load(std::memory_order_seq_cst);
                }
                m_fenceWaiting.store(false, std::memory_order_seq_cst);
            }
        }

        void postRun()
        {
            if (m_run.empty())
                return;
            const uint64_t index = m_posted.load(std::memory_order_relaxed);
            if (index >= kRingSize)
            {
                const auto t0 = std::chrono::steady_clock::now();
                waitDone(index - kRingSize + 1u); // the slot's previous run is finished
                m_stats.ringSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            PostedRun &slot = m_ring[index % kRingSize];
            slot.draws.swap(m_run);
            slot.cluts.swap(m_runCluts);
            slot.stripUnion = m_runStripUnion;
            m_run.clear();
            m_runCluts.clear();
            m_runStripUnion = 0;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            m_posted.notify_all();
            ++m_stats.runs;
        }

        void fence(int reason)
        {
            postRun();
            const uint64_t posted = m_posted.load(std::memory_order_relaxed);
            if (posted > m_fenced)
            {
                const auto t0 = std::chrono::steady_clock::now();
                waitDone(posted);
                m_stats.fenceSec[reason] += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                m_fenced = posted;
                ++m_stats.fenceByReason[reason];
            }
            m_q = {};
            m_qHasKey = false;
        }

        void stopAsyncHelpers()
        {
            fence(kFenceBatchEnd);
            m_asyncStop.store(true, std::memory_order_seq_cst);
            // Wake sleeping helpers with an empty run: they wait for m_posted to change.
            const uint64_t index = m_posted.load(std::memory_order_relaxed);
            if (index >= kRingSize)
                waitDone(index - kRingSize + 1u);
            PostedRun &slot = m_ring[index % kRingSize];
            slot.draws.clear();
            slot.cluts.clear();
            slot.stripUnion = 0;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            m_posted.notify_all();
            for (std::thread &t : m_helpers)
                if (t.joinable())
                    t.join();
            m_helpers.clear();
        }

        // claude-gsbattle: footprint cache (see patch_foot.py).
        static bool footCacheEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FOOT_CACHE");
                const bool enabled = !(v && v[0] == '0');
                std::cerr << "[gs-foot] draw footprints " << (enabled ? "reused while the draw state is unchanged" : "computed for every draw (PS2X_GS_FOOT_CACHE=0)") << std::endl;
                return enabled;
            }();
            return on;
        }
        struct FootCache
        {
            bool valid = false;
            bool tme = false;
            bool ownKnown = false;
            bool own = false;
            GSContext ctx{};
            Footprint f;
        };
        FootCache m_foot;
        FootCache &footEntry(const GSPrimitiveBatch &b)
        {
            const bool tme = b.state.prim.tme;
            if (!footCacheEnabled() || !m_foot.valid || m_foot.tme != tme ||
                std::memcmp(&m_foot.ctx, &b.state.context, sizeof(GSContext)) != 0)
            {
                m_foot.valid = true;
                m_foot.tme = tme;
                std::memcpy(&m_foot.ctx, &b.state.context, sizeof(GSContext));
                m_foot.f = {};
                drawFootprint(b, m_foot.f);
                m_foot.ownKnown = false;
            }
            return m_foot;
        }
        const Footprint &footprintOf(const GSPrimitiveBatch &b)
        {
            return footEntry(b).f;
        }
        bool ownTargetOf(const GSPrimitiveBatch &b)
        {
            FootCache &e = footEntry(b);
            if (!e.ownKnown)
            {
                e.own = samplesOwnTarget(b);
                e.ownKnown = true;
            }
            return e.own;
        }

        // A CPU draw that can run on the helpers.
        void queueDraw(const GSPrimitiveBatch &b)
        {
            const Footprint f = footprintOf(b);
            const uint64_t fk = frameKeyOf(b), zk = zbufKeyOf(b);
            if (crossesQueued(f))
                fence(kFenceDraw);
            else if (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w))
                fence(kFenceTarget);
            if (m_run.size() >= 256u)
                postRun();
            if (m_run.empty())
            {
                m_runCluts.resize(1);
                m_cpu->CopyClutUnlocked(m_runCluts[0]);
            }
            const uint32_t strips = stripMaskOf(b);
            m_run.push_back({&b, static_cast<uint32_t>(m_runCluts.size() - 1u), strips});
            m_runStripUnion |= strips;
            orInto(m_q.w, f.w);
            orInto(m_q.w32, f.w32);
            orInto(m_q.rFull, f.rFull);
            orInto(m_q.rHigh, f.rHigh);
            m_qHasKey = true;
            m_qFrameKey = fk;
            m_qZbufKey = zk;
            ++m_stats.parallelDraws;
        }

        // Pages an upload into the current transfer may write: the page rows
        // and columns of the destination rectangle (plus the next page when
        // DBP is not page aligned, as the rectangle then spills over).
        Footprint uploadFootprint() const
        {
            Footprint f;
            const auto &t = m_lastTransfer;
            const uint32_t psm = t.bitbltbuf.dpsm;
            uint32_t pw = 64u, ph = 32u;
            pageSize(psm, pw, ph);
            const uint32_t widthPx = std::max<uint32_t>(t.bitbltbuf.dbw, 1u) * 64u;
            const uint32_t pagesWide = (widthPx + pw - 1u) / pw;
            const uint32_t x0 = t.trxpos.dsax, y0 = t.trxpos.dsay;
            const uint32_t x1 = x0 + std::max<uint32_t>(t.trxreg.rrw, 1u) - 1u;
            const uint32_t y1 = y0 + std::max<uint32_t>(t.trxreg.rrh, 1u) - 1u;
            const uint32_t basePage = static_cast<uint32_t>(t.bitbltbuf.dbp) >> 5;
            const uint32_t spill = (t.bitbltbuf.dbp & 31u) != 0u ? 1u : 0u;
            const bool high = psm != GS_PSM_CT24 && psm != GS_PSM_Z24;
            const auto mark = [&](uint32_t page, uint32_t count) {
                markPages(f.w, page, count);
                if (high)
                    markPages(f.w32, page, count);
            };
            if (y1 / ph - y0 / ph >= 512u)
            {
                mark(basePage, 512u);
                return f;
            }
            for (uint32_t py = y0 / ph; py <= y1 / ph; ++py)
            {
                const uint32_t rowPage = basePage + py * pagesWide;
                if (x1 >= widthPx)
                    mark(rowPage, pagesWide + spill);
                else
                    mark(rowPage + x0 / pw, x1 / pw - x0 / pw + 1u + spill);
            }
            return f;
        }

        Footprint clutFootprint(const Command &c) const
        {
            Footprint f;
            uint32_t count = 2u;
            if (c.tex0.csm != 0u)
                count = bufferPageCount(c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cov) + 1u;
            markPages(f.rFull, static_cast<uint32_t>(c.tex0.cbp) >> 5, count);
            return f;
        }

        // Runs a command on the GS thread, after a fence if its pages touch queued draws.
        void runCommand(Command &c, const Footprint *f)
        {
            if (!f || commandConflicts(*f))
            {
                if (!m_run.empty() || m_posted.load(std::memory_order_relaxed) > m_fenced)
                {
                    ++m_stats.joinCommand;
                    ++m_stats.joinByKind[static_cast<int>(c.kind)];
                }
                fence(f ? kFenceCommand : kFenceUnknown);
            }
            else
                ++m_stats.overlapped;
            const auto t0 = std::chrono::steady_clock::now();
            execute(c);
            const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (c.kind == Kind::UploadImage) m_stats.uploadSec += dt;
            else if (c.kind == Kind::Submit) m_stats.serialSec += dt;
            else if (c.kind == Kind::LoadClut) m_stats.clutSec += dt;
        }

        // claude-gsbattle: frees finished command batches off the GS thread.
        static bool reapEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_REAP");
                const bool enabled = !(v && v[0] == '0');
                std::cerr << "[gs-reap] finished batches freed on " << (enabled ? "a separate thread" : "the GS thread (PS2X_GS_REAP=0)") << std::endl;
                return enabled;
            }();
            return on;
        }

        class BatchReaper
        {
        public:
            BatchReaper()
            {
                if (reapEnabled())
                    m_thread = std::thread([this] { loop(); });
            }
            ~BatchReaper()
            {
                if (m_thread.joinable())
                {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_stop = true;
                    }
                    m_cv.notify_one();
                    m_thread.join();
                }
            }
            // Takes the batches (leaves them empty); frees them here when reaping is off.
            void reap(std::deque<std::deque<Command>> &retired, std::deque<Command> &batch)
            {
                if (!m_thread.joinable())
                {
                    retired.clear();
                    batch.clear();
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    for (std::deque<Command> &b : retired)
                        m_garbage.push_back(std::move(b));
                    m_garbage.push_back(std::move(batch));
                }
                retired.clear();
                batch = {};
                m_cv.notify_one();
            }

        private:
            void loop()
            {
                ps2x_prof::registerCurrentThread("gsreap");
                std::vector<std::deque<Command>> work;
                std::unique_lock<std::mutex> lock(m_mutex);
                for (;;)
                {
                    m_cv.wait(lock, [this] { return m_stop || !m_garbage.empty(); });
                    if (m_garbage.empty() && m_stop)
                        return;
                    work.swap(m_garbage);
                    lock.unlock();
                    work.clear(); // the frees
                    lock.lock();
                }
            }

            std::mutex m_mutex;
            std::condition_variable m_cv;
            std::vector<std::deque<Command>> m_garbage;
            bool m_stop = false;
            std::thread m_thread;
        };

        void workerLoopAsync()
        {
            startAsyncHelpers();
            BatchReaper reaper;
            std::deque<Command> batch;
            std::vector<SpriteDraw> gpuRun;
            Footprint gpuFootprint;
            gpuRun.reserve(kGpuSpriteBatchLimit);
            const auto flushGpu = [&] {
                if (gpuRun.empty())
                    return;
                if (commandConflicts(gpuFootprint))
                    fence(kFenceGpu);
                else
                    ++m_stats.overlapped;
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                    submitGpuSprites(gpuRun);
                    m_stats.gpuSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                }
                gpuRun.clear();
                gpuFootprint = {};
            };
            const char *setting = std::getenv("PS2X_GS_VULKAN_BATCH");
            const size_t gpuLimit = setting && std::strcmp(setting, "0") == 0 ? 1 : kGpuSpriteBatchLimit;
            // Batches whose draws may still be queued on the helpers (runs point
            // into them), and how many commands they hold: reported as completed
            // (drain()) only once the helpers have finished them.
            std::deque<std::deque<Command>> retired;
            uint64_t retiredCommands = 0;
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                    if (m_queue.empty() && m_stop)
                        break;
                    batch.swap(m_queue);
                }
                const auto batchStart = std::chrono::steady_clock::now();
                m_stats.idleSec += std::chrono::duration<double>(batchStart - m_batchEnd).count();
                m_spaceCv.notify_all();
                uint64_t executed = 0;
                for (Command &c : batch)
                {
                    try
                    {
                        if (c.kind == Kind::Submit)
                        {
                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f = footprintOf(c.batch);
                                orInto(gpuFootprint.w, f.w);
                                orInto(gpuFootprint.w32, f.w32);
                                orInto(gpuFootprint.rFull, f.rFull);
                                orInto(gpuFootprint.rHigh, f.rHigh);
                                gpuRun.push_back(std::move(*sprite));
                                if (gpuRun.size() == gpuLimit)
                                    flushGpu();
                                ++executed;
                                continue;
                            }
                            flushGpu();
                            if (ownTargetOf(c.batch))
                            {
                                const Footprint f = footprintOf(c.batch);
                                ++m_stats.serialOwnTarget;
                                runCommand(c, &f); // single-threaded, as before
                            }
                            else
                                queueDraw(c.batch);
                        }
                        else
                        {
                            flushGpu();
                            switch (c.kind)
                            {
                            case Kind::LoadClut:
                            {
                                const Footprint f = clutFootprint(c);
                                runCommand(c, &f);
                                // Draws already in the open run keep their snapshot.
                                if (!m_run.empty())
                                {
                                    m_runCluts.emplace_back();
                                    m_cpu->CopyClutUnlocked(m_runCluts.back());
                                }
                                break;
                            }
                            case Kind::TextureFlush:
                                execute(c); // helpers use their own caches, cleared every run
                                break;
                            case Kind::BeginTransfer:
                                if (c.transfer.direction == 0u)
                                {
                                    m_lastTransfer = c.transfer;
                                    execute(c); // host -> local: no VRAM access yet
                                }
                                else
                                    runCommand(c, nullptr);
                                break;
                            case Kind::UploadImage:
                            {
                                const Footprint f = uploadFootprint();
                                runCommand(c, &f);
                                break;
                            }
                            default:
                                runCommand(c, nullptr);
                                break;
                            }
                        }
                    }
                    catch (const std::exception &e)
                    {
                        std::cerr << "[gs:thread] backend call failed: " << e.what() << std::endl;
                    }
                    catch (...)
                    {
                        std::cerr << "[gs:thread] backend call failed" << std::endl;
                    }
                    ++executed;
                }
                flushGpu();
                postRun();
                bool more = false;
                if (deferBatchFence() && retired.size() < 8u)
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    more = !m_queue.empty() && !m_stop;
                }
                if (more && m_posted.load(std::memory_order_relaxed) > m_fenced)
                {
                    // More commands are waiting: keep this batch alive and go on
                    // without waiting for its draws.
                    retiredCommands += executed;
                    retired.push_back(std::move(batch));
                    batch = {};
                    ++m_stats.deferredBatches;
                }
                else
                {
                    fence(kFenceBatchEnd); // the runs point into 'batch' and the retired batches
                    reaper.reap(retired, batch);
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_completed += executed + retiredCommands;
                    }
                    retiredCommands = 0;
                    m_doneCv.notify_all();
                }
                m_batchEnd = std::chrono::steady_clock::now();
                m_stats.busySec += std::chrono::duration<double>(m_batchEnd - batchStart).count();
                maybePrintStats();
            }
            fence(kFenceBatchEnd);
            retired.clear();
            if (retiredCommands)
            {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_completed += retiredCommands;
                }
                m_doneCv.notify_all();
            }
            maybePrintStats(true);
            stopAsyncHelpers();
        }

        void workerLoop()
        {
            ps2x_prof::registerCurrentThread("gs");
            const bool parallel = m_cpu != nullptr && workerCount() > 1u;
            if (parallel && asyncEnabled())
            {
                workerLoopAsync();
                return;
            }
            if (parallel)
                startHelpers();
            std::deque<Command> batch;
            std::vector<SpriteDraw> gpuRun;
            gpuRun.reserve(kGpuSpriteBatchLimit);
            const auto flushGpu = [&] {
                if (gpuRun.empty())
                    return;
                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                submitGpuSprites(gpuRun);
                gpuRun.clear();
            };
            const char* setting = std::getenv("PS2X_GS_VULKAN_BATCH");
            const size_t gpuLimit = setting && std::strcmp(setting, "0") == 0 ? 1 : kGpuSpriteBatchLimit;
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                    if (m_queue.empty() && m_stop)
                        break;
                    batch.swap(m_queue);
                }
                m_spaceCv.notify_all();
                uint64_t executed = 0;
                for (Command &c : batch)
                {
                    try
                    {
                        auto sprite = parallel && c.kind == Kind::Submit && c.batch.vertexCount != 0u
                            ? prepareGpuSprite(c.batch) : std::nullopt;
                        if (sprite)
                        {
                            if (gpuRun.empty())
                                flushRun();
                            gpuRun.push_back(std::move(*sprite));
                            if (gpuRun.size() == gpuLimit)
                                flushGpu();
                            ++executed;
                            continue;
                        }
                        // Preserve order for every CPU draw, transfer, CLUT load and VBlank.
                        flushGpu();
                        if (parallel && c.kind == Kind::Submit)
                        {
                            if (c.batch.vertexCount != 0u)
                            {
                                if (samplesOwnTarget(c.batch))
                                {
                                    flushRun();
                                    ++m_stats.serialOwnTarget;
                                    if (std::getenv("PS2X_GS_PARDEBUG") && m_stats.serialOwnTarget <= 20u)
                                    {
                                        const auto &cx = c.batch.state.context;
                                        std::cerr << "[gs:par-serial] fbmsk=0x" << std::hex << cx.frame.fbmsk << " test=0x" << cx.test << std::dec << " fbp=" << cx.frame.fbp << " fbw=" << cx.frame.fbw << " fpsm=" << static_cast<int>(cx.frame.psm)
                                                  << " zbp=" << cx.zbuf.zbp << " zpsm=" << static_cast<int>(cx.zbuf.psm) << " zmsk=" << cx.zbuf.zmask
                                                  << " ztst=" << ((cx.test >> 17) & 3u) << " y1=" << cx.scissor.y1
                                                  << " tbp0=" << cx.tex0.tbp0 << " tbw=" << static_cast<int>(cx.tex0.tbw) << " tpsm=" << static_cast<int>(cx.tex0.psm)
                                                  << " tw=" << static_cast<int>(cx.tex0.tw) << " th=" << static_cast<int>(cx.tex0.th)
                                                  << " clamp=0x" << std::hex << cx.clamp << std::dec << std::endl;
                                    }
                                    m_inner->Submit(c.batch); // single-threaded, as before
                                }
                                else
                                {
                                    const int reason = m_run.empty() ? 0 : needsJoin(m_plan, c.batch);
                                    if (m_run.size() >= 256u || reason != 0)
                                    {
                                        if (reason == 1) ++m_stats.joinTarget;
                                        else if (reason == 2) ++m_stats.joinTexture;
                                        else ++m_stats.joinFull;
                                        flushRun();
                                    }
                                    if (m_run.empty())
                                    {
                                        m_runCluts.resize(1);
                                        m_cpu->CopyClutUnlocked(m_runCluts[0]);
                                    }
                                    addToPlan(m_plan, c.batch);
                                    m_run.push_back({&c.batch, static_cast<uint32_t>(m_runCluts.size() - 1u)});
                                    ++m_stats.parallelDraws;
                                }
                            }
                        }
                        else if (parallel && c.kind == Kind::LoadClut && !m_run.empty() && !clutSourceDirty(m_plan, c))
                        {
                            // CLUT load inside a run: the source was not drawn
                            // to in this run, so loading it now reads the same
                            // VRAM as after the run. Earlier draws keep their
                            // CLUT snapshot; later ones get the new one.
                            execute(c);
                            m_runCluts.emplace_back();
                            m_cpu->CopyClutUnlocked(m_runCluts.back());
                        }
                        else if (parallel && c.kind == Kind::TextureFlush)
                        {
                            // No join needed: TEXFLUSH only drops the single-
                            // thread texture page cache. Parallel runs use their
                            // own caches, refreshed at every run start, and a
                            // draw that reads pages drawn earlier in the run
                            // already forces a join.
                            execute(c);
                        }
                        else
                        {
                            if (!m_run.empty())
                            {
                                ++m_stats.joinCommand;
                                ++m_stats.joinByKind[static_cast<int>(c.kind)];
                            }
                            flushRun();
                            execute(c);
                        }
                    }
                    catch (const std::exception &e)
                    {
                        std::cerr << "[gs:thread] backend call failed: " << e.what() << std::endl;
                    }
                    catch (...)
                    {
                        std::cerr << "[gs:thread] backend call failed" << std::endl;
                    }
                    ++executed;
                }
                flushGpu();
                flushRun(); // the run points into 'batch'
                maybePrintStats();
                batch.clear();
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_completed += executed;
                }
                m_doneCv.notify_all();
            }
            maybePrintStats(true);
            if (parallel)
                stopHelpers();
        }

        std::unique_ptr<GSRasterBackend> m_inner;
        GSCpuBackend *m_cpu = nullptr; // m_inner, when it is the CPU rasteriser
        // VBlank snapshot for presentation (see Present).
        std::mutex m_markMutex;
        mutable std::mutex m_transferCacheMutex;
        GSTransferSnapshot m_transferCache{};
        uint8_t *m_vram = nullptr;
        uint32_t m_vramSize = 0;
        std::vector<uint8_t> m_markVram;
        uint64_t m_markRegs[7]{};
        bool m_hasMark = false;
        GSCpuBackend m_presentBackend;
        bool m_presentBackendReady = false;
        // claude-vsyncsnap: snapshot slots (see takeVsyncSnapshot). Guarded by m_markMutex except
        // the VRAM bytes, which only the GS thread writes, and only into a slot nobody reads.
        struct MarkSlot
        {
            std::vector<uint8_t> vram;
            uint64_t regs[7]{};
            GSCpuBackend present;
            bool ready = false;   // present.Initialize done for the current vram buffer
            uint32_t readers = 0; // Present calls using this slot now
        };
        MarkSlot m_slots[3];
        int m_latestSlot = -1;
        std::condition_variable m_slotCv;
        uint64_t m_snapCount = 0;
        double m_snapCopySec = 0, m_snapLockSec = 0;
        std::vector<std::thread> m_helpers;
        std::unique_ptr<GSMem::TexturePageCache[]> m_textureCaches;
        struct RunDraw
        {
            const GSPrimitiveBatch *batch;
            uint32_t clut; // index into m_runCluts
            uint32_t strips = ~0u; // async: row strips the draw can touch (bit s: rows with (y >> band shift) % 32 == s)
        };
        std::vector<RunDraw> m_run;
        // CLUT snapshots for the run: [0] at run start, one more after every
        // CLUT load inside the run (loads no longer end the run).
        std::vector<std::array<uint16_t, 512>> m_runCluts;
        PagePlan m_plan;
        // Asynchronous runs (workerLoopAsync).
        struct PostedRun
        {
            std::vector<RunDraw> draws;
            std::vector<std::array<uint16_t, 512>> cluts;
            uint32_t stripUnion = 0;
        };
        static constexpr uint64_t kRingSize = 64;
        std::array<PostedRun, kRingSize> m_ring;
        std::atomic<uint64_t> m_posted{0};                          // runs posted to the helpers
        std::array<std::atomic<uint64_t>, kStrips> m_stripDone{};   // per strip: runs finished
        std::array<std::atomic<bool>, kStrips> m_stripBusy{};       // per strip: a helper is drawing it
        std::atomic<bool> m_asyncStop{false};
        uint32_t m_runStripUnion = 0;
        std::atomic<bool> m_fenceWaiting{false};
        uint64_t m_fenced = 0;                           // runs known finished (GS thread)
        Footprint m_q;                                   // pages of draws since the last fence
        bool m_qHasKey = false;
        uint64_t m_qFrameKey = 0, m_qZbufKey = 0;
        GSTransferCommand m_lastTransfer{};
        std::chrono::steady_clock::time_point m_batchEnd = std::chrono::steady_clock::now();
        std::atomic<uint64_t> m_jobGeneration{0};
        std::atomic<uint32_t> m_jobRemaining{0};
        std::atomic<bool> m_helpersStop{false};
        mutable std::mutex m_mutex;
        std::condition_variable m_workCv;
        std::condition_variable m_spaceCv;
        mutable std::condition_variable m_doneCv;
        std::deque<Command> m_queue;
        uint64_t m_submitted = 0;
        uint64_t m_completed = 0;
        bool m_stop = false;
        std::thread m_worker; // last: starts after the members above exist
    };

    std::atomic<GSThreadedBackend *> GSThreadedBackend::s_active{nullptr};

    std::unique_ptr<GSRasterBackend> makeDefaultBackend()
    {
        static const bool threaded = []
        {
            const char *v = std::getenv("PS2X_GS_THREAD");
            return !(v && v[0] == '0');
        }();
        if (threaded)
            return std::make_unique<GSThreadedBackend>(std::make_unique<GSCpuBackend>());
        return std::make_unique<GSCpuBackend>();
    }
}

// VBlank hook for the threaded GS (called by EeScheduler on the game thread).
// MTVU worker (PS2_MEMORY.cpp, PS2X_MTVU).
void ps2x_mtvuSync(int reason);
bool ps2x_mtvuOnWorkerThread();
bool ps2x_mtvuActive();
bool ps2x_mtvuDeferVsyncMark(const uint64_t regs[7]);
bool ps2x_mtvuDeferGsWriteRegister(uint8_t reg, uint64_t value);
void ps2x_mtvuSetGsWriteRegister(void (*fn)(void *, uint8_t, uint64_t), void *user);

namespace
{
    constexpr int kMtvuReasonGsApi = 5;    // Ps2xMtvuReason::kMtvuGsApi
    constexpr int kMtvuReasonExternal = 8; // Ps2xMtvuReason::kMtvuExternal

    // EE-side GS entry points first wait for the MTVU worker (no-op on the worker itself,
    // or when it is not running). Called before m_stateMutex is taken.
    inline void mtvuSyncForGsApi()
    {
        ps2x_mtvuSync(kMtvuReasonGsApi);
    }

    std::atomic<GS *> g_gsInstance{nullptr};
    thread_local bool t_gsForceReadVram = false;

    void gsWriteRegisterThunk(void *user, uint8_t reg, uint64_t value)
    {
        static_cast<GS *>(user)->writeRegister(reg, value);
    }
}

void ps2x_gsVsyncMarkValues(const uint64_t regs[7])
{
    if (GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire))
        backend->PushVsyncMark(regs);
}

void ps2x_gsVsyncMark(const GSRegisters &regs)
{
    const uint64_t values[7] = {regs.pmode, regs.smode2, regs.dispfb1, regs.display1,
                                regs.dispfb2, regs.display2, regs.bgcolor};
    if (ps2x_mtvuDeferVsyncMark(values))
        return;
    ps2x_gsVsyncMarkValues(values);
}

// Waits for the MTVU worker (unless called on it) and then for the GS thread: afterwards
// GS VRAM holds everything submitted so far. Used by F9 snapshots and the PS2X_GSDUMP
// flip history.
void ps2x_gsSyncAll()
{
    ps2x_mtvuSync(kMtvuReasonExternal);
    if (GS *gs = g_gsInstance.load(std::memory_order_acquire))
    {
        t_gsForceReadVram = true;
        (void)gs->ReadVram(0u, 0u, 1u, 0u, 0u);
        t_gsForceReadVram = false;
    }
}

GS::GS()
    : m_backend(makeDefaultBackend())
{
    reset();
}

void GS::init(uint8_t *vram, uint32_t vramSize, GSRegisters *privRegs)
{
    mtvuSyncForGsApi();
    g_gsInstance.store(this, std::memory_order_release);
    ps2x_mtvuSetGsWriteRegister(&gsWriteRegisterThunk, this);
    m_localMemoryStorage = vram;
    m_localMemorySize = vramSize;
    m_privRegs = privRegs;
    if (!m_backend)
        m_backend = makeDefaultBackend();
    m_backend->Initialize(vram, vramSize);
    reset();
}

void GS::reset()
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    std::memset(m_ctx, 0, sizeof(m_ctx));
    m_prim = {};
    m_primRegister = {};
    m_prmodeRegister = {};
    m_curR = 0x80;
    m_curG = 0x80;
    m_curB = 0x80;
    m_curA = 0x80;
    m_curQ = 1.0f;
    m_curS = 0.0f;
    m_curT = 0.0f;
    m_curU = 0;
    m_curV = 0;
    m_curFog = 0;
    m_fogR = 0;
    m_fogG = 0;
    m_fogB = 0;
    m_prmodecont = true;
    m_pabe = false;
    m_scanmsk = 0u;
    m_dimx = 0u;
    m_dthe = 0u;
    m_colclamp = 0u;
    m_texa = {0u, false, 0u};
    m_texclut = {0u, 0u, 0u};
    m_bitbltbuf = {};
    m_trxpos = {};
    m_trxreg = {};
    m_trxdir = 3;
    m_vtxCount = 0;
    m_vtxIndex = 0;
    m_preferredDisplaySourceFrame = {};
    m_preferredDisplayDestFbp = 0;
    m_hasPreferredDisplaySource = false;
    if (m_backend)
    {
        m_backend->Flush();
        m_backend->Sync(GSSyncReason::Reset);
        m_backend->Reset();
    }
    {
        std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
        m_hostPresentationFrame.clear();
        m_hostPresentationWidth = 0u;
        m_hostPresentationHeight = 0u;
        m_hostPresentationDisplayFbp = 0u;
        m_hostPresentationSourceFbp = 0u;
        m_hostPresentationUsedPreferred = false;
        m_hasHostPresentationFrame = false;
    }

    m_debugHistoryWrite = 0;
    m_debugHistoryCount = 0;
    m_debugNextSeq = 1;
    m_debugFrameIndex = 0;
    m_debugLastVsyncTick = UINT64_MAX;

    for (int i = 0; i < 2; ++i)
    {
        m_ctx[i].frame.fbw = 10;
        m_ctx[i].scissor = {0, 639, 0, 447};
        m_ctx[i].xyoffset = {0, 0};
    }
}

GSContext &GS::activeContext()
{
    return m_ctx[m_prim.ctxt ? 1 : 0];
}

void GS::snapshotVRAM()
{
    // Presentation/debug snapshots run outside m_stateMutex so the EE can keep
    // feeding the GS while a backend performs host-side conversion. Keep the
    // selected backend alive and unswappable for the duration of the call.
    std::lock_guard<std::mutex> backendLock(m_backendLifetimeMutex);
    if (!m_backend)
        return;
    std::vector<uint8_t> snapshot;
    m_backend->Sync(GSSyncReason::DebugReadback);
    m_backend->SnapshotVram(snapshot);
    std::lock_guard<std::mutex> lock(m_snapshotMutex);
    m_displaySnapshot.swap(snapshot);
}

const uint8_t *GS::lockDisplaySnapshot(uint32_t &outSize)
{
    m_snapshotMutex.lock();
    if (m_displaySnapshot.empty())
    {
        outSize = 0;
        return nullptr;
    }

    outSize = static_cast<uint32_t>(m_displaySnapshot.size());
    return m_displaySnapshot.data();
}

GSDebugSnapshot GS::getDebugSnapshot() const
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);

    GSDebugSnapshot snapshot{};
    snapshot.ctx[0] = m_ctx[0];
    snapshot.ctx[1] = m_ctx[1];
    snapshot.prim = m_prim;
    snapshot.texa = m_texa;
    snapshot.texclut = m_texclut;
    snapshot.scanmsk = m_scanmsk;
    snapshot.dimx = m_dimx;
    snapshot.dthe = m_dthe;
    snapshot.colclamp = m_colclamp;
    snapshot.bitbltbuf = m_bitbltbuf;
    snapshot.trxpos = m_trxpos;
    snapshot.trxreg = m_trxreg;
    const GSTransferSnapshot transfer = m_backend ? m_backend->GetTransferSnapshot() : GSTransferSnapshot{};
    snapshot.trxdir = transfer.direction;
    snapshot.transferX = transfer.x;
    snapshot.transferY = transfer.y;
    snapshot.transferTotalPixels = transfer.totalPixels;
    snapshot.transferCopiedPixels = transfer.copiedPixels;
    snapshot.lastDisplayBaseBytes = m_lastDisplayBaseBytes;
    snapshot.preferredDisplaySourceFrame = m_preferredDisplaySourceFrame;
    snapshot.preferredDisplayDestFbp = m_preferredDisplayDestFbp;
    snapshot.hasPreferredDisplaySource = m_hasPreferredDisplaySource;
    {
        std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
        snapshot.hostPresentationWidth = m_hostPresentationWidth;
        snapshot.hostPresentationHeight = m_hostPresentationHeight;
        snapshot.hostPresentationDisplayFbp = m_hostPresentationDisplayFbp;
        snapshot.hostPresentationSourceFbp = m_hostPresentationSourceFbp;
        snapshot.hostPresentationUsedPreferred = m_hostPresentationUsedPreferred;
        snapshot.hasHostPresentationFrame = m_hasHostPresentationFrame;
    }
    snapshot.localToHostPendingBytes = transfer.localToHostPendingBytes;
    return snapshot;
}

std::vector<GSDebugHistoryEntry> GS::getDebugHistory() const
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);

    std::vector<GSDebugHistoryEntry> out;
    out.reserve(m_debugHistoryCount);
    const size_t first = (m_debugHistoryWrite + kDebugHistoryCapacity - m_debugHistoryCount) % kDebugHistoryCapacity;
    for (size_t i = 0; i < m_debugHistoryCount; ++i)
    {
        out.push_back(m_debugHistory[(first + i) % kDebugHistoryCapacity]);
    }
    return out;
}

void GS::clearDebugHistory()
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    m_debugHistoryWrite = 0;
    m_debugHistoryCount = 0;
    m_debugNextSeq = 1;
    m_debugFrameIndex = 0;
    m_debugLastVsyncTick = UINT64_MAX;
}

bool GS::isDebugHistoryPaused() const
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    return m_debugHistoryPaused;
}

void GS::setDebugHistoryPaused(bool paused)
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    m_debugHistoryPaused = paused;
}

GSDebugHistoryEntry GS::makeDebugEventUnlocked(GSDebugEventKind kind) const
{
    GSDebugHistoryEntry entry{};
    entry.kind = kind;
    entry.prim = m_prim;
    const uint32_t ci = m_prim.ctxt ? 1u : 0u;
    entry.frame = m_ctx[ci].frame;
    entry.zbuf = m_ctx[ci].zbuf;
    entry.tex0 = m_ctx[ci].tex0;
    entry.scissor = m_ctx[ci].scissor;
    entry.test = m_ctx[ci].test;
    entry.alpha = m_ctx[ci].alpha;
    entry.bitbltbuf = m_bitbltbuf;
    entry.trxpos = m_trxpos;
    entry.trxreg = m_trxreg;

    return entry;
}

void GS::recordDebugEventUnlocked(GSDebugHistoryEntry entry)
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    const uint64_t tick = m_privRegs ? m_privRegs->vsyncTick.load(std::memory_order_acquire) : 0u;
    if (m_debugLastVsyncTick == UINT64_MAX)
    {
        m_debugLastVsyncTick = tick;
    }
    else if (tick != m_debugLastVsyncTick)
    {
        ++m_debugFrameIndex;
        m_debugLastVsyncTick = tick;
    }

    entry.seq = m_debugNextSeq++;
    entry.vsyncTick = tick;
    entry.frameIndex = m_debugFrameIndex;

    m_debugHistory[m_debugHistoryWrite] = entry;
    m_debugHistoryWrite = (m_debugHistoryWrite + 1u) % kDebugHistoryCapacity;
    if (m_debugHistoryCount < kDebugHistoryCapacity)
    {
        ++m_debugHistoryCount;
    }
}

void GS::recordGifTagDebugEventUnlocked(uint32_t sizeBytes, uint32_t nloop, uint8_t flg, uint32_t nreg)
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    GSDebugHistoryEntry entry = makeDebugEventUnlocked(GSDebugEventKind::GifTag);
    entry.gifSizeBytes = sizeBytes;
    entry.gifNloop = nloop;
    entry.gifFlg = flg;
    entry.gifNreg = static_cast<uint8_t>(std::min<uint32_t>(nreg, 16u));
    recordDebugEventUnlocked(entry);
}

void GS::recordRegisterDebugEventUnlocked(uint8_t regAddr, uint64_t value)
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    switch (regAddr)
    {
    case GS_REG_PRIM:
    case GS_REG_TEX0_1:
    case GS_REG_TEX0_2:
    case GS_REG_TEX2_1:
    case GS_REG_TEX2_2:
    case GS_REG_TEXA:
    case GS_REG_TEXCLUT:
    case GS_REG_FRAME_1:
    case GS_REG_FRAME_2:
    case GS_REG_ZBUF_1:
    case GS_REG_ZBUF_2:
    case GS_REG_ALPHA_1:
    case GS_REG_ALPHA_2:
    case GS_REG_TEST_1:
    case GS_REG_TEST_2:
    case GS_REG_SCISSOR_1:
    case GS_REG_SCISSOR_2:
    case GS_REG_XYOFFSET_1:
    case GS_REG_XYOFFSET_2:
    case GS_REG_BITBLTBUF:
    case GS_REG_TRXPOS:
    case GS_REG_TRXREG:
    case GS_REG_TRXDIR:
        break;
    default:
        return;
    }

    GSDebugHistoryEntry entry = makeDebugEventUnlocked(GSDebugEventKind::Register);
    entry.reg = regAddr;
    entry.regValue = value;
    recordDebugEventUnlocked(entry);
}

void GS::recordDrawDebugEventUnlocked(int vertexCount)
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    if (vertexCount <= 0)
    {
        return;
    }

    GSDebugHistoryEntry entry = makeDebugEventUnlocked(GSDebugEventKind::Draw);
    entry.vertexCount = static_cast<uint32_t>(vertexCount);

    const int count = std::min(vertexCount, kMaxVerts);
    entry.xMin = entry.xMax = m_vtxQueue[0].x;
    entry.yMin = entry.yMax = m_vtxQueue[0].y;
    entry.zMin = entry.zMax = m_vtxQueue[0].z;
    entry.aMin = entry.aMax = m_vtxQueue[0].a;

    for (int i = 1; i < count; ++i)
    {
        const GSVertex &v = m_vtxQueue[i];
        entry.xMin = std::min(entry.xMin, v.x);
        entry.xMax = std::max(entry.xMax, v.x);
        entry.yMin = std::min(entry.yMin, v.y);
        entry.yMax = std::max(entry.yMax, v.y);
        entry.zMin = std::min(entry.zMin, v.z);
        entry.zMax = std::max(entry.zMax, v.z);
        entry.aMin = std::min(entry.aMin, v.a);
        entry.aMax = std::max(entry.aMax, v.a);
    }

    recordDebugEventUnlocked(entry);
}

void GS::recordTransferDebugEventUnlocked()
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    GSDebugHistoryEntry entry = makeDebugEventUnlocked(GSDebugEventKind::Transfer);
    const GSTransferSnapshot transfer = m_backend ? m_backend->GetTransferSnapshot() : GSTransferSnapshot{};
    entry.trxdir = transfer.direction;
    entry.transferPixels = transfer.totalPixels;
    recordDebugEventUnlocked(entry);
}

void GS::recordPresentDebugEventUnlocked(uint32_t displayFbp, uint32_t sourceFbp, uint32_t width, uint32_t height, bool usedPreferred)
{
    if (m_debugHistoryPaused)
    {
        return;
    }

    GSDebugHistoryEntry entry = makeDebugEventUnlocked(GSDebugEventKind::Present);
    entry.displayFbp = displayFbp;
    entry.sourceFbp = sourceFbp;
    entry.width = width;
    entry.height = height;
    entry.usedPreferred = usedPreferred;
    recordDebugEventUnlocked(entry);
}

bool GS::getPreferredDisplaySource(GSFrameReg &outSource, uint32_t &outDestFbp) const
{
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    if (!m_hasPreferredDisplaySource)
    {
        outSource = {};
        outDestFbp = 0u;
        return false;
    }

    outSource = m_preferredDisplaySourceFrame;
    outDestFbp = m_preferredDisplayDestFbp;
    return true;
}

void GS::unlockDisplaySnapshot()
{
    m_snapshotMutex.unlock();
}

uint32_t GS::getLastDisplayBaseBytes() const
{
    return m_lastDisplayBaseBytes;
}

void GS::refreshDisplaySnapshot()
{
    snapshotVRAM();
}

GSPresentationRequest GS::buildPresentationRequestUnlocked() const
{
    GSPresentationRequest request{};
    if (!m_privRegs)
        return request;
    request.pmode = m_privRegs->pmode;
    request.smode2 = m_privRegs->smode2;
    request.dispfb1 = m_privRegs->dispfb1;
    request.display1 = m_privRegs->display1;
    request.dispfb2 = m_privRegs->dispfb2;
    request.display2 = m_privRegs->display2;
    request.bgcolor = m_privRegs->bgcolor;
    request.vsyncTick = m_privRegs->vsyncTick.load(std::memory_order_acquire);
    request.contextFrames[0] = m_ctx[0].frame;
    request.contextFrames[1] = m_ctx[1].frame;
    request.preferredSource = m_preferredDisplaySourceFrame;
    request.preferredDestFbp = m_preferredDisplayDestFbp;
    request.hasPreferredSource = m_hasPreferredDisplaySource;
    return request;
}

void GS::latchHostPresentationFrame()
{
    GSPresentationRequest request{};
    {
        std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
        if (!m_backend || !m_privRegs)
        {
            std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
            m_hostPresentationFrame.clear();
            m_hasHostPresentationFrame = false;
            m_hostPresentationWidth = m_hostPresentationHeight = 0u;
            return;
        }
        request = buildPresentationRequestUnlocked();
    }
    {
        // PS2X_PRESENT_LOCKED=0 restores the old (racy) behaviour for comparison.
        static const bool lockedPresent = []
        {
            const char *v = std::getenv("PS2X_PRESENT_LOCKED");
            return !(v && v[0] == '0');
        }();
        if (lockedPresent)
        {
            request.refreshUser = m_privRegs;
            request.refreshUnderLock = [](void *user, GSPresentationRequest &r)
            {
                const auto *regs = static_cast<const GSRegisters *>(user);
                r.pmode = regs->pmode;
                r.smode2 = regs->smode2;
                r.dispfb1 = regs->dispfb1;
                r.display1 = regs->display1;
                r.dispfb2 = regs->dispfb2;
                r.display2 = regs->display2;
                r.bgcolor = regs->bgcolor;
            };
        }
    }

    PresentationFrame frame{};
    {
        std::lock_guard<std::mutex> backendLock(m_backendLifetimeMutex);
        if (m_backend)
        {
            m_backend->Flush();
            m_backend->Sync(GSSyncReason::Presentation);
            frame = m_backend->Present(request);
        }
    }

    const bool hasFrame = static_cast<bool>(frame);
    const uint32_t displayFbp = frame.displayFbp;
    const uint32_t sourceFbp = frame.sourceFbp;
    const uint32_t width = frame.width;
    const uint32_t height = frame.height;
    const bool usedPreferred = frame.usedPreferred;
    {
        std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
        m_hostPresentationFrame = std::move(frame.pixels);
        m_hostPresentationWidth = width;
        m_hostPresentationHeight = height;
        m_hostPresentationDisplayFbp = displayFbp;
        m_hostPresentationSourceFbp = sourceFbp;
        m_hostPresentationUsedPreferred = usedPreferred;
        m_hasHostPresentationFrame = hasFrame;
    }

    if (hasFrame)
    {
        std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
        recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
    }
}

bool GS::copyLatchedHostPresentationFrame(std::vector<uint8_t> &outPixels,
                                          uint32_t &outWidth,
                                          uint32_t &outHeight,
                                          uint32_t *outDisplayFbp,
                                          uint32_t *outSourceFbp,
                                          bool *outUsedPreferred) const
{
    std::lock_guard<std::mutex> lock(m_presentationMutex);
    if (!m_hasHostPresentationFrame || m_hostPresentationFrame.empty())
    {
        outPixels.clear();
        outWidth = 0u;
        outHeight = 0u;
        if (outDisplayFbp)
            *outDisplayFbp = 0u;
        if (outSourceFbp)
            *outSourceFbp = 0u;
        if (outUsedPreferred)
            *outUsedPreferred = false;
        return false;
    }

    outWidth = m_hostPresentationWidth;
    outHeight = m_hostPresentationHeight;
    if (outDisplayFbp)
        *outDisplayFbp = m_hostPresentationDisplayFbp;
    if (outSourceFbp)
        *outSourceFbp = m_hostPresentationSourceFbp;
    if (outUsedPreferred)
        *outUsedPreferred = m_hostPresentationUsedPreferred;

    const size_t packedRowBytes = static_cast<size_t>(outWidth) * 4u;
    outPixels.resize(packedRowBytes * static_cast<size_t>(outHeight));
    if (outWidth != 0u && outHeight != 0u)
    {
        const size_t sourceRowBytes = static_cast<size_t>(kHostFrameWidth) * 4u;
        for (uint32_t y = 0; y < outHeight; ++y)
        {
            const size_t srcOffset = static_cast<size_t>(y) * sourceRowBytes;
            const size_t dstOffset = static_cast<size_t>(y) * packedRowBytes;
            if (srcOffset + packedRowBytes > m_hostPresentationFrame.size() ||
                dstOffset + packedRowBytes > outPixels.size())
            {
                outPixels.clear();
                outWidth = 0u;
                outHeight = 0u;
                if (outDisplayFbp)
                    *outDisplayFbp = 0u;
                if (outSourceFbp)
                    *outSourceFbp = 0u;
                if (outUsedPreferred)
                    *outUsedPreferred = false;
                return false;
            }

            std::memcpy(outPixels.data() + dstOffset,
                        m_hostPresentationFrame.data() + srcOffset,
                        packedRowBytes);
        }
    }
    return true;
}

void GS::processGIFPacket(const uint8_t *data, uint32_t sizeBytes)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    if (!data || sizeBytes < 16 || !m_backend)
        return;

    if (tryProcessNativeImageUploadPacket(data, sizeBytes))
        return;

    PS2_IF_AGRESSIVE_LOGS({
        const uint32_t packetIndex = s_debugGifPacketCount.fetch_add(1, std::memory_order_relaxed);
        if (packetIndex < 48u)
        {
            const uint64_t tagLo = loadLE64(data);
            const uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFFu);
            const uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3u);
            uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xFu);
            if (nreg == 0u)
                nreg = 16u;
            RUNTIME_LOG("[gs:gif] idx=" << packetIndex
                                        << " size=" << sizeBytes
                                        << " nloop=" << nloop
                                        << " flg=" << static_cast<uint32_t>(flg)
                                        << " nreg=" << nreg
                                        << " ctx0fbp=" << m_ctx[0].frame.fbp
                                        << " ctx1fbp=" << m_ctx[1].frame.fbp
                                        << std::endl);
        }
    });

    uint32_t offset = 0;
    while (offset + 16 <= sizeBytes)
    {
        uint64_t tagLo = loadLE64(data + offset);
        uint64_t tagHi = loadLE64(data + offset + 8);
        offset += 16;

        m_curQ = 1.0f;

        uint32_t nloop = static_cast<uint32_t>(tagLo & 0x7FFF);
        uint8_t flg = static_cast<uint8_t>((tagLo >> 58) & 0x3);
        uint32_t nreg = static_cast<uint32_t>((tagLo >> 60) & 0xF);
        if (nreg == 0)
            nreg = 16;

        recordGifTagDebugEventUnlocked(sizeBytes, nloop, flg, nreg);

        bool pre = ((tagLo >> 46) & 1) != 0;
        if (pre)
        {
            writeRegisterUnlocked(GS_REG_PRIM, (tagLo >> 47) & 0x7FF);
        }

        uint8_t regs[16];
        for (uint32_t i = 0; i < nreg; ++i)
            regs[i] = static_cast<uint8_t>((tagHi >> (i * 4)) & 0xF);

        if (flg == GIF_FMT_PACKED)
        {
            for (uint32_t loop = 0; loop < nloop; ++loop)
            {
                for (uint32_t r = 0; r < nreg; ++r)
                {
                    if (offset + 16 > sizeBytes)
                        return;
                    uint64_t lo = loadLE64(data + offset);
                    uint64_t hi = loadLE64(data + offset + 8);
                    offset += 16;
                    writeRegisterPacked(regs[r], lo, hi);
                }
            }
        }
        else if (flg == GIF_FMT_REGLIST)
        {
            for (uint32_t loop = 0; loop < nloop; ++loop)
            {
                for (uint32_t r = 0; r < nreg; ++r)
                {
                    if (offset + 8 > sizeBytes)
                        return;
                    writeRegisterUnlocked(regs[r], loadLE64(data + offset));
                    offset += 8;
                }
            }
            if ((nloop * nreg) & 1)
                offset += 8;
        }
        else if (flg == GIF_FMT_IMAGE || flg == GIF_FMT_DISABLED)
        {
            // FLG=3 ("disabled" in the GS manual) behaves exactly like IMAGE: NLOOP qwords of image data.
            uint32_t imageBytes = nloop * 16;
            if (offset + imageBytes > sizeBytes)
                imageBytes = sizeBytes - offset;
            processImageData(data + offset, imageBytes);
            offset += imageBytes;
        }
    }
}

bool GS::processNativePackedGIFPacket(const uint8_t *data, uint32_t sizeBytes)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    if (!data || sizeBytes < 16u || !m_backend)
        return false;

    if (!validatePackedGifPacket(data, sizeBytes))
        return false;

    const bool processed = visitPackedGifPacket(data, sizeBytes, [&](const PackedGifPacketTag &tag)
                                                {
        m_curQ = 1.0f;

        recordGifTagDebugEventUnlocked(sizeBytes, tag.nloop, GIF_FMT_PACKED, tag.nreg);

        const bool pre = ((tag.lo >> 46u) & 1u) != 0u;
        if (pre)
            writeRegisterUnlocked(GS_REG_PRIM, (tag.lo >> 47u) & 0x7FFu);

        uint32_t offset = tag.payloadOffset;
        for (uint32_t loop = 0u; loop < tag.nloop; ++loop)
        {
            for (uint32_t r = 0u; r < tag.nreg; ++r)
            {
                const uint64_t lo = loadLE64(data + offset);
                const uint64_t hi = loadLE64(data + offset + 8u);
                offset += 16u;
                writeRegisterPacked(tag.regs[r], lo, hi);
            }
        }

        return true; });

    if (!processed)
        return false;

    ++m_nativePackedGIFPacketCount;
    return true;
}

void GS::uploadImageNative(uint64_t bitbltbuf,
                           uint64_t trxpos,
                           uint64_t trxreg,
                           uint64_t trxdir,
                           const uint8_t *data,
                           uint32_t sizeBytes)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    uploadImageNativeUnlocked(bitbltbuf, trxpos, trxreg, trxdir, data, sizeBytes);
}

void GS::uploadImageNativeUnlocked(uint64_t bitbltbuf,
                                   uint64_t trxpos,
                                   uint64_t trxreg,
                                   uint64_t trxdir,
                                   const uint8_t *data,
                                   uint32_t sizeBytes)
{
    if (!data || sizeBytes == 0 || !m_backend)
        return;

    writeRegisterUnlocked(GS_REG_BITBLTBUF, bitbltbuf);
    writeRegisterUnlocked(GS_REG_TRXPOS, trxpos);
    writeRegisterUnlocked(GS_REG_TRXREG, trxreg);
    writeRegisterUnlocked(GS_REG_TRXDIR, trxdir);
    processImageData(data, sizeBytes);
    ++m_nativeImageUploadCount;
}

bool GS::tryProcessNativeImageUploadPacket(const uint8_t *data, uint32_t sizeBytes)
{
    constexpr uint32_t kSetupRegisters = 4u;
    constexpr uint32_t kPackedAdPayloadBytes = kSetupRegisters * 16u;
    constexpr uint64_t kPackedAdDescriptor = 0x0Eull;

    if (!data || sizeBytes < 16u + kPackedAdPayloadBytes + 16u)
        return false;

    const uint64_t setupTagLo = loadLE64(data);
    const uint64_t setupTagHi = loadLE64(data + 8u);
    const uint32_t setupNloop = static_cast<uint32_t>(setupTagLo & 0x7FFFu);
    const uint8_t setupFlg = static_cast<uint8_t>((setupTagLo >> 58u) & 0x3u);
    uint32_t setupNreg = static_cast<uint32_t>((setupTagLo >> 60u) & 0xFu);
    if (setupNreg == 0u)
        setupNreg = 16u;

    if (setupNloop != kSetupRegisters ||
        setupFlg != GIF_FMT_PACKED ||
        setupNreg != 1u ||
        (setupTagHi & 0xFull) != kPackedAdDescriptor)
    {
        return false;
    }

    uint64_t regs[kSetupRegisters] = {};
    uint32_t offset = 16u;
    constexpr uint8_t expectedRegs[kSetupRegisters] = {
        GS_REG_BITBLTBUF,
        GS_REG_TRXPOS,
        GS_REG_TRXREG,
        GS_REG_TRXDIR,
    };

    for (uint32_t i = 0; i < kSetupRegisters; ++i)
    {
        regs[i] = loadLE64(data + offset);
        const uint64_t reg = loadLE64(data + offset + 8u);
        if ((reg & 0xFFu) != expectedRegs[i])
            return false;
        offset += 16u;
    }

    const uint32_t trxdirMode = static_cast<uint32_t>(regs[3] & 0x3ull);
    const uint32_t rrw = static_cast<uint32_t>(regs[2] & 0xFFFull);
    const uint32_t rrh = static_cast<uint32_t>((regs[2] >> 32u) & 0xFFFull);
    if (trxdirMode != 0u || rrw == 0u || rrh == 0u)
        return false;

    if (offset + 16u > sizeBytes)
        return false;

    const uint64_t imageTagLo = loadLE64(data + offset);
    const uint8_t imageFlg = static_cast<uint8_t>((imageTagLo >> 58u) & 0x3u);
    const uint32_t imageNloop = static_cast<uint32_t>(imageTagLo & 0x7FFFu);
    if (imageFlg != GIF_FMT_IMAGE || imageNloop == 0u)
        return false;

    offset += 16u;
    const uint64_t imageBytes64 = static_cast<uint64_t>(imageNloop) * 16ull;
    if (imageBytes64 > 0xFFFFFFFFull)
        return false;
    const uint32_t imageBytes = static_cast<uint32_t>(imageBytes64);
    if (offset + imageBytes != sizeBytes)
        return false;

    uploadImageNativeUnlocked(regs[0], regs[1], regs[2], regs[3], data + offset, imageBytes);
    return true;
}

void GS::writeRegisterPacked(uint8_t regDesc, uint64_t lo, uint64_t hi)
{
    switch (regDesc)
    {
    case 0x00:
        writeRegisterUnlocked(GS_REG_PRIM, lo & 0x7FF);
        break;
    case 0x01:
        m_curR = static_cast<uint8_t>(lo & 0xFF);
        m_curG = static_cast<uint8_t>((lo >> 32) & 0xFF);
        m_curB = static_cast<uint8_t>(hi & 0xFF);
        m_curA = static_cast<uint8_t>((hi >> 32) & 0xFF);
        break;
    case 0x02:
    {
        uint32_t sBits = static_cast<uint32_t>(lo & 0xFFFFFFFF);
        uint32_t tBits = static_cast<uint32_t>((lo >> 32) & 0xFFFFFFFF);
        uint32_t qBits = static_cast<uint32_t>(hi & 0xFFFFFFFF);
        std::memcpy(&m_curS, &sBits, 4);
        std::memcpy(&m_curT, &tBits, 4);
        std::memcpy(&m_curQ, &qBits, 4);
        if (m_curQ == 0.0f)
            m_curQ = 1.0f;
        break;
    }
    case 0x03:
        m_curU = static_cast<uint16_t>(lo & 0x3FFFu);
        m_curV = static_cast<uint16_t>((lo >> 32) & 0x3FFFu);
        break;
    case 0x04:
    {
        uint16_t x = static_cast<uint16_t>(lo & 0xFFFF);
        uint16_t y = static_cast<uint16_t>((lo >> 32) & 0xFFFF);
        uint32_t z = static_cast<uint32_t>((hi >> 4) & 0xFFFFFF);
        uint8_t f = static_cast<uint8_t>((hi >> 36) & 0xFF);
        bool adk = ((hi >> 47) & 1) != 0;
        PS2_IF_AGRESSIVE_LOGS({
            const uint32_t debugIndex = s_debugGsPackedVertexCount.fetch_add(1, std::memory_order_relaxed);
            if (debugIndex < 64u)
            {
                RUNTIME_LOG("[gs:packed-xyzf] idx=" << debugIndex
                                                    << " x=" << x
                                                    << " y=" << y
                                                    << " z=0x" << std::hex << z
                                                    << std::dec
                                                    << " fog=" << static_cast<uint32_t>(f)
                                                    << " kick=" << static_cast<uint32_t>(!adk ? 1u : 0u)
                                                    << " prim=" << static_cast<uint32_t>(m_prim.type)
                                                    << std::endl);
            }
        });
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(x) / 16.0f;
        vtx.y = static_cast<float>(y) / 16.0f;
        vtx.z = static_cast<float>(z);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vtx.fog = f;
        vertexKick(!adk);
        break;
    }
    case 0x05:
    {
        uint16_t x = static_cast<uint16_t>(lo & 0xFFFF);
        uint16_t y = static_cast<uint16_t>((lo >> 32) & 0xFFFF);
        uint32_t z = static_cast<uint32_t>(hi & 0xFFFFFFFF);
        bool adk = ((hi >> 47) & 1) != 0;
        PS2_IF_AGRESSIVE_LOGS({
            const uint32_t debugIndex = s_debugGsPackedVertexCount.fetch_add(1, std::memory_order_relaxed);
            if (debugIndex < 64u)
            {
                RUNTIME_LOG("[gs:packed-xyz] idx=" << debugIndex
                                                   << " x=" << x
                                                   << " y=" << y
                                                   << " z=0x" << std::hex << z
                                                   << std::dec
                                                   << " kick=" << static_cast<uint32_t>(!adk ? 1u : 0u)
                                                   << " prim=" << static_cast<uint32_t>(m_prim.type)
                                                   << std::endl);
            }
        });
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(x) / 16.0f;
        vtx.y = static_cast<float>(y) / 16.0f;
        vtx.z = static_cast<float>(z);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vtx.fog = m_curFog;
        vertexKick(!adk);
        break;
    }
    case 0x0A:
        m_curFog = static_cast<uint8_t>((hi >> 36) & 0xFF);
        break;
    case 0x0C:
    {
        PS2_IF_AGRESSIVE_LOGS({
            const uint32_t debugIndex = s_debugGsPackedVertexCount.fetch_add(1, std::memory_order_relaxed);
            if (debugIndex < 64u)
            {
                RUNTIME_LOG("[gs:packed-xyzf3] idx=" << debugIndex
                                                     << " x=" << static_cast<uint32_t>(lo & 0xFFFFu)
                                                     << " y=" << static_cast<uint32_t>((lo >> 32) & 0xFFFFu)
                                                     << " kick=0"
                                                     << " prim=" << static_cast<uint32_t>(m_prim.type)
                                                     << std::endl);
            }
        });
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(lo & 0xFFFF) / 16.0f;
        vtx.y = static_cast<float>((lo >> 32) & 0xFFFF) / 16.0f;
        vtx.z = static_cast<float>((hi >> 4) & 0xFFFFFF);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vtx.fog = static_cast<uint8_t>((hi >> 36) & 0xFF);
        vertexKick(false);
        break;
    }
    case 0x0D:
    {
        PS2_IF_AGRESSIVE_LOGS({
            const uint32_t debugIndex = s_debugGsPackedVertexCount.fetch_add(1, std::memory_order_relaxed);
            if (debugIndex < 64u)
            {
                RUNTIME_LOG("[gs:packed-xyz3] idx=" << debugIndex
                                                    << " x=" << static_cast<uint32_t>(lo & 0xFFFFu)
                                                    << " y=" << static_cast<uint32_t>((lo >> 32) & 0xFFFFu)
                                                    << " kick=0"
                                                    << " prim=" << static_cast<uint32_t>(m_prim.type)
                                                    << std::endl);
            }
        });
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(lo & 0xFFFF) / 16.0f;
        vtx.y = static_cast<float>((lo >> 32) & 0xFFFF) / 16.0f;
        vtx.z = static_cast<float>(hi & 0xFFFFFFFF);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vtx.fog = m_curFog;
        vertexKick(false);
        break;
    }
    case 0x0E:
    {
        uint8_t addr = static_cast<uint8_t>(hi & 0xFF);
        writeRegisterUnlocked(addr, lo);
        break;
    }
    case 0x0F:
        break;
    default:
        writeRegisterUnlocked(regDesc, lo);
        break;
    }
}

void GS::writeRegister(uint8_t regAddr, uint64_t value)
{
    // With the MTVU worker running, a register write from an EE-side HLE stub is queued
    // behind the GIF traffic submitted before it (the real libgraph calls send these by
    // GIF DMA). 0x59-0x5C/0x5F set the privileged display registers the EE reads back, so
    // those wait for the worker and run now.
    const bool privDisplayReg = (regAddr >= 0x59u && regAddr <= 0x5Cu) || regAddr == 0x5Fu;
    if (!privDisplayReg && ps2x_mtvuDeferGsWriteRegister(regAddr, value))
        return;
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    writeRegisterUnlocked(regAddr, value);
}

void GS::writeRegisterUnlocked(uint8_t regAddr, uint64_t value)
{
    const bool interestingReg =
        regAddr == GS_REG_PRIM ||
        regAddr == GS_REG_RGBAQ ||
        regAddr == GS_REG_ST ||
        regAddr == GS_REG_UV ||
        regAddr == GS_REG_XYZ2 ||
        regAddr == GS_REG_XYZ3 ||
        regAddr == GS_REG_XYZF2 ||
        regAddr == GS_REG_XYZF3 ||
        regAddr == GS_REG_TEX0_1 ||
        regAddr == GS_REG_TEX0_2 ||
        regAddr == GS_REG_TEX2_1 ||
        regAddr == GS_REG_TEX2_2 ||
        regAddr == GS_REG_TEXCLUT ||
        regAddr == GS_REG_TEXA ||
        regAddr == GS_REG_XYOFFSET_1 ||
        regAddr == GS_REG_XYOFFSET_2 ||
        regAddr == GS_REG_SCISSOR_1 ||
        regAddr == GS_REG_SCISSOR_2 ||
        regAddr == GS_REG_FRAME_1 ||
        regAddr == GS_REG_FRAME_2 ||
        regAddr == GS_REG_ALPHA_1 ||
        regAddr == GS_REG_ALPHA_2 ||
        regAddr == GS_REG_TEST_1 ||
        regAddr == GS_REG_TEST_2 ||
        regAddr == GS_REG_BITBLTBUF ||
        regAddr == GS_REG_TRXPOS ||
        regAddr == GS_REG_TRXREG ||
        regAddr == GS_REG_TRXDIR;

    PS2_IF_AGRESSIVE_LOGS({
        if (interestingReg)
        {
            const uint32_t debugIndex = s_debugGsRegisterCount.fetch_add(1, std::memory_order_relaxed);
            if (debugIndex < 128u)
            {
                RUNTIME_LOG("[gs:reg] idx=" << debugIndex
                                            << " reg=0x" << std::hex << static_cast<uint32_t>(regAddr)
                                            << " value=0x" << value
                                            << std::dec
                                            << std::endl);
            }
        }
    });

    const bool isCopyRelevantReg =
        regAddr == GS_REG_PRIM ||
        regAddr == GS_REG_TEX0_2 ||
        regAddr == GS_REG_TEX1_2 ||
        regAddr == GS_REG_ALPHA_2 ||
        regAddr == GS_REG_TEST_2 ||
        regAddr == GS_REG_PABE ||
        regAddr == GS_REG_FRAME_2 ||
        regAddr == GS_REG_XYOFFSET_2 ||
        regAddr == GS_REG_SCISSOR_2;
    PS2_IF_AGRESSIVE_LOGS({
        if (isCopyRelevantReg &&
            s_debugCopyRegCount.fetch_add(1u, std::memory_order_relaxed) < 64u)
        {
            RUNTIME_LOG("[gs:copy-reg] reg=0x"
                        << std::hex << static_cast<uint32_t>(regAddr)
                        << " value=0x" << value
                        << std::dec
                        << " primCtxt=" << static_cast<uint32_t>(m_prim.ctxt)
                        << " ctx0fbp=" << m_ctx[0].frame.fbp
                        << " ctx1fbp=" << m_ctx[1].frame.fbp
                        << std::endl);
        }
    });

    switch (regAddr)
    {
    case GS_REG_PRIM:
    {
        m_primRegister = decodePrimRegister(value);
        if (m_prmodecont)
        {
            m_prim = m_primRegister;
        }
        else
        {
            // PRIM always selects the primitive topology. With AC=0, all
            // rendering attributes remain sourced from PRMODE.
            m_prim.type = m_primRegister.type;
        }
        m_vtxCount = 0;
        m_vtxIndex = 0;
        break;
    }
    case GS_REG_RGBAQ:
    {
        m_curR = static_cast<uint8_t>(value & 0xFF);
        m_curG = static_cast<uint8_t>((value >> 8) & 0xFF);
        m_curB = static_cast<uint8_t>((value >> 16) & 0xFF);
        m_curA = static_cast<uint8_t>((value >> 24) & 0xFF);
        uint32_t qBits = static_cast<uint32_t>((value >> 32) & 0xFFFFFFFF);
        std::memcpy(&m_curQ, &qBits, 4);
        if (m_curQ == 0.0f)
            m_curQ = 1.0f;
        break;
    }
    case GS_REG_ST:
    {
        uint32_t sBits = static_cast<uint32_t>(value & 0xFFFFFFFF);
        uint32_t tBits = static_cast<uint32_t>((value >> 32) & 0xFFFFFFFF);
        std::memcpy(&m_curS, &sBits, 4);
        std::memcpy(&m_curT, &tBits, 4);
        break;
    }
    case GS_REG_UV:
    {
        m_curU = static_cast<uint16_t>(value & 0x3FFFu);
        m_curV = static_cast<uint16_t>((value >> 16) & 0x3FFFu);
        break;
    }
    case GS_REG_XYZF2:
    case GS_REG_XYZF3:
    {
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(value & 0xFFFF) / 16.0f;
        vtx.y = static_cast<float>((value >> 16) & 0xFFFF) / 16.0f;
        vtx.z = static_cast<double>((value >> 32) & 0xFFFFFF);
        vtx.fog = static_cast<uint8_t>((value >> 56) & 0xFF);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vertexKick(regAddr == GS_REG_XYZF2);
        break;
    }
    case GS_REG_XYZ2:
    case GS_REG_XYZ3:
    {
        GSVertex &vtx = m_vtxQueue[m_vtxCount % kMaxVerts];
        vtx.x = static_cast<float>(value & 0xFFFF) / 16.0f;
        vtx.y = static_cast<float>((value >> 16) & 0xFFFF) / 16.0f;
        vtx.z = static_cast<double>((value >> 32) & 0xFFFFFFFF);
        vtx.r = m_curR;
        vtx.g = m_curG;
        vtx.b = m_curB;
        vtx.a = m_curA;
        vtx.q = m_curQ;
        vtx.s = m_curS;
        vtx.t = m_curT;
        vtx.u = m_curU;
        vtx.v = m_curV;
        vtx.fog = m_curFog;
        vertexKick(regAddr == GS_REG_XYZ2);
        break;
    }
    case GS_REG_TEX0_1:
    case GS_REG_TEX0_2:
    {
        int ci = (regAddr == GS_REG_TEX0_2) ? 1 : 0;
        auto &t = m_ctx[ci].tex0;
        t.tbp0 = static_cast<uint32_t>(value & 0x3FFF);
        t.tbw = static_cast<uint8_t>((value >> 14) & 0x3F);
        t.psm = static_cast<uint8_t>((value >> 20) & 0x3F);
        t.tw = static_cast<uint8_t>((value >> 26) & 0xF);
        t.th = static_cast<uint8_t>((value >> 30) & 0xF);
        t.tcc = static_cast<uint8_t>((value >> 34) & 0x1);
        t.tfx = static_cast<uint8_t>((value >> 35) & 0x3);
        t.cbp = static_cast<uint32_t>((value >> 37) & 0x3FFF);
        t.cpsm = static_cast<uint8_t>((value >> 51) & 0xF);
        t.csm = static_cast<uint8_t>((value >> 55) & 0x1);
        t.csa = static_cast<uint8_t>((value >> 56) & 0x1F);
        t.cld = static_cast<uint8_t>((value >> 61) & 0x7);
        m_backend->LoadClut(t, m_texclut);
        break;
    }
    case GS_REG_CLAMP_1:
    case GS_REG_CLAMP_2:
    {
        int ci = (regAddr == GS_REG_CLAMP_2) ? 1 : 0;
        m_ctx[ci].clamp = value;
        break;
    }
    case GS_REG_FOG:
        m_curFog = static_cast<uint8_t>((value >> 56) & 0xFF);
        break;
    case GS_REG_TEX1_1:
    case GS_REG_TEX1_2:
    {
        int ci = (regAddr == GS_REG_TEX1_2) ? 1 : 0;
        m_ctx[ci].tex1 = value;
        break;
    }
    case GS_REG_TEX2_1:
    case GS_REG_TEX2_2:
    {
        int ci = (regAddr == GS_REG_TEX2_2) ? 1 : 0;
        auto &t = m_ctx[ci].tex0;
        t.psm = static_cast<uint8_t>((value >> 20) & 0x3F);
        t.cbp = static_cast<uint32_t>((value >> 37) & 0x3FFF);
        t.cpsm = static_cast<uint8_t>((value >> 51) & 0xF);
        t.csm = static_cast<uint8_t>((value >> 55) & 0x1);
        t.csa = static_cast<uint8_t>((value >> 56) & 0x1F);
        t.cld = static_cast<uint8_t>((value >> 61) & 0x7);
        m_backend->LoadClut(t, m_texclut);
        break;
    }
    case GS_REG_XYOFFSET_1:
    case GS_REG_XYOFFSET_2:
    {
        int ci = (regAddr == GS_REG_XYOFFSET_2) ? 1 : 0;
        m_ctx[ci].xyoffset.ofx = static_cast<uint16_t>(value & 0xFFFF);
        m_ctx[ci].xyoffset.ofy = static_cast<uint16_t>((value >> 32) & 0xFFFF);
        break;
    }
    case GS_REG_PRMODECONT:
    {
        m_prmodecont = (value & 1) != 0;
        const GSPrimType type = m_primRegister.type;
        m_prim = m_prmodecont ? m_primRegister : m_prmodeRegister;
        m_prim.type = type;
        break;
    }
    case GS_REG_PRMODE:
    {
        m_prmodeRegister = decodePrimRegister(value);
        if (!m_prmodecont)
        {
            const GSPrimType type = m_primRegister.type;
            m_prim = m_prmodeRegister;
            m_prim.type = type;
        }
        break;
    }
    case GS_REG_TEXCLUT:
        m_texclut.cbw = static_cast<uint8_t>(value & 0x3Fu);
        m_texclut.cou = static_cast<uint8_t>((value >> 6) & 0x3Fu);
        m_texclut.cov = static_cast<uint16_t>((value >> 12) & 0x3FFu);
        break;
    case GS_REG_SCISSOR_1:
    case GS_REG_SCISSOR_2:
    {
        int ci = (regAddr == GS_REG_SCISSOR_2) ? 1 : 0;
        m_ctx[ci].scissor.x0 = static_cast<uint16_t>(value & 0x7FF);
        m_ctx[ci].scissor.x1 = static_cast<uint16_t>((value >> 16) & 0x7FF);
        m_ctx[ci].scissor.y0 = static_cast<uint16_t>((value >> 32) & 0x7FF);
        m_ctx[ci].scissor.y1 = static_cast<uint16_t>((value >> 48) & 0x7FF);
        break;
    }
    case GS_REG_ALPHA_1:
    case GS_REG_ALPHA_2:
    {
        int ci = (regAddr == GS_REG_ALPHA_2) ? 1 : 0;
        m_ctx[ci].alpha = value;
        break;
    }
    case GS_REG_TEST_1:
    case GS_REG_TEST_2:
    {
        int ci = (regAddr == GS_REG_TEST_2) ? 1 : 0;
        m_ctx[ci].test = value;
        break;
    }
    case GS_REG_FRAME_1:
    case GS_REG_FRAME_2:
    {
        int ci = (regAddr == GS_REG_FRAME_2) ? 1 : 0;
        m_ctx[ci].frame.fbp = static_cast<uint32_t>(value & 0x1FF);
        m_ctx[ci].frame.fbw = static_cast<uint32_t>((value >> 16) & 0x3F);
        m_ctx[ci].frame.psm = static_cast<uint8_t>((value >> 24) & 0x3F);
        m_ctx[ci].frame.fbmsk = static_cast<uint32_t>((value >> 32) & 0xFFFFFFFF);
        break;
    }
    case GS_REG_ZBUF_1:
    case GS_REG_ZBUF_2:
    {
        int ci = (regAddr == GS_REG_ZBUF_2) ? 1 : 0;
        m_ctx[ci].zbuf.zbp = value & 0x1FF;
        m_ctx[ci].zbuf.psm = ((value >> 24) & 0xF) | 0x30;
        m_ctx[ci].zbuf.zmask = (value >> 32) & 1;
        break;
    }
    case GS_REG_FBA_1:
    case GS_REG_FBA_2:
    {
        int ci = (regAddr == GS_REG_FBA_2) ? 1 : 0;
        m_ctx[ci].fba = value;
        break;
    }
    case GS_REG_BITBLTBUF:
    {
        m_bitbltbuf.sbp = static_cast<uint32_t>(value & 0x3FFF);
        m_bitbltbuf.sbw = static_cast<uint8_t>((value >> 16) & 0x3F);
        m_bitbltbuf.spsm = static_cast<uint8_t>((value >> 24) & 0x3F);
        m_bitbltbuf.dbp = static_cast<uint32_t>((value >> 32) & 0x3FFF);
        m_bitbltbuf.dbw = static_cast<uint8_t>((value >> 48) & 0x3F);
        m_bitbltbuf.dpsm = static_cast<uint8_t>((value >> 56) & 0x3F);
        break;
    }
    case GS_REG_TRXPOS:
    {
        m_trxpos.ssax = static_cast<uint16_t>(value & 0x7FF);
        m_trxpos.ssay = static_cast<uint16_t>((value >> 16) & 0x7FF);
        m_trxpos.dsax = static_cast<uint16_t>((value >> 32) & 0x7FF);
        m_trxpos.dsay = static_cast<uint16_t>((value >> 48) & 0x7FF);
        m_trxpos.dir = static_cast<uint8_t>((value >> 59) & 0x3);
        break;
    }
    case GS_REG_TRXREG:
    {
        m_trxreg.rrw = static_cast<uint16_t>(value & 0xFFF);
        m_trxreg.rrh = static_cast<uint16_t>((value >> 32) & 0xFFF);
        break;
    }
    case GS_REG_TRXDIR:
    {
        m_trxdir = static_cast<uint32_t>(value & 0x3);

        if (m_backend)
        {
            GSTransferCommand command{};
            command.bitbltbuf = m_bitbltbuf;
            command.trxpos = m_trxpos;
            command.trxreg = m_trxreg;
            command.direction = m_trxdir;
            m_backend->BeginTransfer(command);
        }
        recordTransferDebugEventUnlocked();
        break;
    }
    case GS_REG_HWREG:
    {
        uint8_t buf[8];
        std::memcpy(buf, &value, 8);
        processImageData(buf, 8);
        break;
    }
    case GS_REG_PABE:
        m_pabe = (value & 1u) != 0u;
        break;
    case GS_REG_FOGCOL:
        m_fogR = static_cast<uint8_t>(value & 0xFFu);
        m_fogG = static_cast<uint8_t>((value >> 8) & 0xFFu);
        m_fogB = static_cast<uint8_t>((value >> 16) & 0xFFu);
        break;
    case GS_REG_TEXFLUSH:
        if (m_backend)
            m_backend->TextureFlush();
        break;
    case GS_REG_SCANMSK:
        m_scanmsk = value;
        break;
    case GS_REG_DIMX:
        m_dimx = value;
        break;
    case GS_REG_DTHE:
        m_dthe = value;
        break;
    case GS_REG_COLCLAMP:
        m_colclamp = value;
        break;
    case GS_REG_MIPTBP1_1:
    case GS_REG_MIPTBP1_2:
    {
        const int ci = (regAddr == GS_REG_MIPTBP1_2) ? 1 : 0;
        m_ctx[ci].miptbp1 = value;
        break;
    }
    case GS_REG_MIPTBP2_1:
    case GS_REG_MIPTBP2_2:
    {
        const int ci = (regAddr == GS_REG_MIPTBP2_2) ? 1 : 0;
        m_ctx[ci].miptbp2 = value;
        break;
    }
    case GS_REG_TEXA:
    {
        m_texa.ta0 = static_cast<uint8_t>(value & 0xFFu);
        m_texa.aem = ((value >> 15) & 0x1u) != 0u;
        m_texa.ta1 = static_cast<uint8_t>((value >> 32) & 0xFFu);
        PS2_IF_AGRESSIVE_LOGS({
            const uint32_t texaIndex = s_debugTexaWriteCount.fetch_add(1u, std::memory_order_relaxed);
            if (texaIndex < 24u)
            {
                RUNTIME_LOG("[gs:texa] idx=" << texaIndex
                                             << " value=0x" << std::hex << value
                                             << " ta0=0x" << ((value >> 0) & 0xFFu)
                                             << " aem=" << ((value >> 15) & 0x1u)
                                             << " ta1=0x" << ((value >> 32) & 0xFFu)
                                             << std::dec
                                             << std::endl);
            }
        });
        break;
    }
    case GS_REG_SIGNAL:
    {
        if (m_privRegs)
        {
            uint32_t id = static_cast<uint32_t>(value & 0xFFFFFFFF);
            uint32_t mask = static_cast<uint32_t>(value >> 32);
            uint32_t lo = static_cast<uint32_t>(m_privRegs->siglblid & 0xFFFFFFFF);
            lo = (lo & ~mask) | (id & mask);
            m_privRegs->siglblid = (m_privRegs->siglblid & 0xFFFFFFFF00000000ULL) | lo;
            m_privRegs->csr.fetch_or(0x1);
        }
        break;
    }
    case GS_REG_FINISH:
    {
        if (m_backend)
        {
            m_backend->Flush();
            m_backend->Sync(GSSyncReason::Finish);
        }
        if (m_privRegs)
            m_privRegs->csr.fetch_or(0x2);
        break;
    }
    case GS_REG_LABEL:
    {
        if (m_privRegs)
        {
            uint32_t id = static_cast<uint32_t>(value & 0xFFFFFFFF);
            uint32_t mask = static_cast<uint32_t>(value >> 32);
            uint32_t hi = static_cast<uint32_t>(m_privRegs->siglblid >> 32);
            hi = (hi & ~mask) | (id & mask);
            m_privRegs->siglblid = (static_cast<uint64_t>(hi) << 32) | (m_privRegs->siglblid & 0xFFFFFFFF);
        }
        break;
    }
    case 0x59:
        if (m_privRegs)
            m_privRegs->dispfb1 = value;
        break;
    case 0x5a:
        if (m_privRegs)
            m_privRegs->display1 = value;
        break;
    case 0x5b:
        if (m_privRegs)
            m_privRegs->dispfb2 = value;
        break;
    case 0x5c:
        if (m_privRegs)
            m_privRegs->display2 = value;
        break;
    case 0x5f:
        if (m_privRegs)
            m_privRegs->bgcolor = value;
        break;
    default:
        break;
    }

    recordRegisterDebugEventUnlocked(regAddr, value);
}

void GS::vertexKick(bool drawing)
{
    ++m_vtxCount;
    ++m_vtxIndex;

    PS2_IF_AGRESSIVE_LOGS({
        const uint32_t debugIndex = s_debugGsVertexKickCount.fetch_add(1, std::memory_order_relaxed);
        if (debugIndex < 96u)
        {
            RUNTIME_LOG("[gs:kick] idx=" << debugIndex
                                         << " drawing=" << static_cast<uint32_t>(drawing ? 1u : 0u)
                                         << " prim=" << static_cast<uint32_t>(m_prim.type)
                                         << " vtxCount=" << m_vtxCount
                                         << std::endl);
        }
    });

    int needed = 0;
    switch (m_prim.type)
    {
    case GS_PRIM_POINT:
        needed = 1;
        break;
    case GS_PRIM_LINE:
        needed = 2;
        break;
    case GS_PRIM_LINESTRIP:
        needed = 2;
        break;
    case GS_PRIM_TRIANGLE:
        needed = 3;
        break;
    case GS_PRIM_TRISTRIP:
        needed = 3;
        break;
    case GS_PRIM_TRIFAN:
        needed = 3;
        break;
    case GS_PRIM_SPRITE:
        needed = 2;
        break;
    default:
        return;
    }

    if (m_vtxCount < needed)
        return;

    if (drawing && m_backend)
    {
        GSPrimitiveBatch batch = buildDrawBatch(needed);
        updatePreferredDisplaySourceForDraw(batch);
        m_backend->Submit(batch);
        ++g_ps2xStatPrims;
        recordDrawDebugEventUnlocked(needed);
    }

    switch (m_prim.type)
    {
    case GS_PRIM_LINE:
    case GS_PRIM_TRIANGLE:
    case GS_PRIM_SPRITE:
    case GS_PRIM_POINT:
        m_vtxCount = 0;
        break;
    case GS_PRIM_LINESTRIP:
        m_vtxQueue[0] = m_vtxQueue[1];
        m_vtxCount = 1;
        break;
    case GS_PRIM_TRISTRIP:
        m_vtxQueue[0] = m_vtxQueue[1];
        m_vtxQueue[1] = m_vtxQueue[2];
        m_vtxCount = 2;
        break;
    case GS_PRIM_TRIFAN:
        m_vtxQueue[1] = m_vtxQueue[2];
        m_vtxCount = 2;
        break;
    default:
        m_vtxCount = 0;
        break;
    }
}

void GS::processImageData(const uint8_t *data, uint32_t sizeBytes)
{
    if (m_backend)
        m_backend->UploadImage(data, sizeBytes);
}


bool GS::clearFramebufferContext(uint32_t contextIndex, uint32_t rgba)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    return m_backend && m_backend->ClearFramebuffer(m_ctx[(contextIndex != 0u) ? 1 : 0], rgba);
}

bool GS::clearActiveFramebuffer(uint32_t rgba)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    return m_backend && m_backend->ClearFramebuffer(activeContext(), rgba);
}

uint32_t GS::consumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    return m_backend ? m_backend->ConsumeLocalToHostBytes(dst, maxBytes) : 0u;
}

void GS::setRasterBackend(std::unique_ptr<GSRasterBackend> backend)
{
    mtvuSyncForGsApi();
    if (!backend)
        backend = makeDefaultBackend();

    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    std::lock_guard<std::mutex> backendLock(m_backendLifetimeMutex);
    if (m_backend)
    {
        m_backend->Flush();
        m_backend->Sync(GSSyncReason::Reset);

        // The external 4 MiB GS allocation is the backend hand-off format.
        // This keeps hot backend replacement deterministic even when a future
        // GPU backend keeps a private/mirrored local-memory representation.
        if (m_localMemoryStorage && m_localMemorySize != 0u)
        {
            std::vector<uint8_t> localMemory;
            m_backend->SnapshotVram(localMemory);
            const size_t bytes = std::min<size_t>(localMemory.size(), m_localMemorySize);
            if (bytes != 0u)
                std::memcpy(m_localMemoryStorage, localMemory.data(), bytes);
        }
    }

    m_backend = std::move(backend);
    m_backend->Initialize(m_localMemoryStorage, m_localMemorySize);
}

uint32_t GS::ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    // ReadVram(0, 0, 1, 0, 0) is the "let the GS thread catch up" call that Stubs/GS.cpp
    // makes on every display flip for the PS2X_GSDUMP history, right before
    // ps2x_gifHistoryFlip. With the MTVU worker running, that flip is queued to the worker,
    // which does the catch-up itself (ps2x_gsSyncAll) at the right point in the stream, so
    // the EE does not wait here. Other reads wait for the worker first.
    if (psm == 0u && base == 0u && bw == 1u && x == 0u && y == 0u && !t_gsForceReadVram &&
        ps2x_mtvuActive() && !ps2x_mtvuOnWorkerThread())
        return 0u;
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    return m_backend ? m_backend->ReadVram(psm, base, bw, x, y) : 0u;
}

void GS::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    mtvuSyncForGsApi();
    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
    if (m_backend)
        m_backend->WriteVram(psm, base, bw, x, y, value);
}

GSPrimitiveBatch GS::buildDrawBatch(int vertexCount) const
{
    GSPrimitiveBatch batch{};
    batch.vertexCount = static_cast<uint8_t>(std::min(vertexCount, 3));
    for (int i = 0; i < batch.vertexCount; ++i)
        batch.vertices[static_cast<size_t>(i)] = m_vtxQueue[i];
    batch.state.context = m_ctx[m_prim.ctxt ? 1 : 0];
    batch.state.prim = m_prim;
    batch.state.texa = m_texa;
    batch.state.texclut = m_texclut;
    batch.state.pabe = m_pabe;
    batch.state.scanmsk = m_scanmsk;
    batch.state.dimx = m_dimx;
    batch.state.dthe = m_dthe;
    batch.state.colclamp = m_colclamp;
    batch.state.fogR = m_fogR;
    batch.state.fogG = m_fogG;
    batch.state.fogB = m_fogB;
    batch.state.textureWidth = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.tw, 10u));
    batch.state.textureHeight = static_cast<uint16_t>(1u << std::min<uint32_t>(batch.state.context.tex0.th, 10u));
    const uint64_t tex1 = batch.state.context.tex1;
    const uint8_t mmag = static_cast<uint8_t>((tex1 >> 5u) & 0x1u);
    const uint8_t mmin = static_cast<uint8_t>((tex1 >> 6u) & 0x7u);
    batch.state.linearFilter = mmag != 0u || mmin == 1u || (mmin & 0x4u) != 0u;
    return batch;
}

void GS::updatePreferredDisplaySourceForDraw(const GSPrimitiveBatch &batch)
{
    const GSDrawState &state = batch.state;
    const GSContext &ctx = state.context;
    if (m_hasPreferredDisplaySource && ctx.frame.fbp == m_preferredDisplayDestFbp)
        m_hasPreferredDisplaySource = false;
    if (state.prim.type != GS_PRIM_SPRITE || batch.vertexCount < 2u)
        return;

    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    int x0 = static_cast<int>(v0.x) - (ctx.xyoffset.ofx >> 4);
    int y0 = static_cast<int>(v0.y) - (ctx.xyoffset.ofy >> 4);
    int x1 = static_cast<int>(v1.x) - (ctx.xyoffset.ofx >> 4);
    int y1 = static_cast<int>(v1.y) - (ctx.xyoffset.ofy >> 4);
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    const int xEnd = x0 + std::max(1, x1 - x0) - 1;
    const int yEnd = y0 + std::max(1, y1 - y0) - 1;
    const uint8_t alphaMode = static_cast<uint8_t>(ctx.alpha & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((ctx.alpha >> 32u) & 0xFFu);
    const bool displayCopy = state.prim.tme && state.prim.abe && state.prim.fst && state.prim.ctxt &&
                             ctx.frame.fbp != ctx.tex0.tbp0 && alphaMode == 0x64u &&
                             (alphaFix == 0x60u || alphaFix == 0x80u) &&
                             x0 <= 0 && y0 <= 0 && xEnd >= 639 && yEnd >= 447;
    if (displayCopy)
    {
        m_preferredDisplaySourceFrame = {ctx.tex0.tbp0, ctx.tex0.tbw, ctx.tex0.psm, 0u};
        m_preferredDisplayDestFbp = ctx.frame.fbp;
        m_hasPreferredDisplaySource = true;
    }
}
