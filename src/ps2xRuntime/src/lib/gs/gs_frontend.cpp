void ps2x_gsPresentInPlace(bool on); // claude-presfast, GS_CPU_BACKEND.cpp
#include <climits>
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

// claude-cmdpool
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void *, const wchar_t *);
// claude-lean
#include <smmintrin.h>
// claude-swmisc
void ps2x_gsLatchDropped();
#include <immintrin.h>
#include "runtime/gs/ps2_gs_psmct32.h"
static std::vector<uint8_t> &presentSpare()
{
    thread_local std::vector<uint8_t> v; // the window thread's: the buffer of a picture no longer shown
    return v;
}
#ifdef LEAN_AB
#include <atomic>
#include <filesystem>
#include <thread>
static std::atomic<bool> g_leanOn{true};
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void *, const wchar_t *);
static const bool g_leanWatch = []
{
    std::thread([]
    {
        for (;;)
        {
            std::error_code ec;
            g_leanOn.store(!std::filesystem::exists("ab-off.txt", ec), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }).detach();
    return true;
}();
static bool leanOn() { return g_leanOn.load(std::memory_order_relaxed); }
#else
static bool leanOn()
{
    static const bool on = []
    {
        const char *v = std::getenv("PS2X_GS_LEAN");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-lean] palettes loaded again %s\n",
                     enabled ? "are taken from a table (PS2X_GS_LEAN=0 = off)" : "are read from the upload every time (PS2X_GS_LEAN=0)");
        return enabled;
    }();
    return on;
}
#endif
void ps2x_gsGiveFrame(std::vector<uint8_t> &&v); // GS_CPU_BACKEND.cpp
#ifdef CMDPOOL_AB
std::atomic<bool> g_cmdpoolOn{true};
static const bool g_cmdpoolWatch = []
{
    std::thread([]
    {
        for (;;)
        {
            std::error_code ec;
            g_cmdpoolOn.store(!std::filesystem::exists("ab-off.txt", ec), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }).detach();
    return true;
}();
#endif
static bool historyOff()
{
#ifdef CMDPOOL_AB
    return g_cmdpoolOn.load(std::memory_order_relaxed);
#else
    static const bool off = []
    {
        const char *v = std::getenv("PS2X_GS_DEBUG_HISTORY");
        return !(v && v[0] == '1');
    }();
    return off;
#endif
}

// Per-frame statistics (PS2X_FRAMESTATS / PS2X_AUTODUMP, see Stubs/GS.cpp): primitives drawn.
uint32_t g_ps2xStatPrims = 0u;

namespace
{
    // claude-present (see patch_present.py): GS state lock depth of this thread, and a counter
    // that is odd while a thread holding the state lock sleeps in the GS command queue.
    thread_local int t_stateDepth = 0;
    std::atomic<uint64_t> g_holderAsleep{0};
    // Set while the presentation thread waits for the state lock: other threads hold off taking
    // it (up to 2 ms) so the presenter gets it when the current holder lets go.
    std::atomic<bool> g_presenterWaiting{false};

    struct StateLock
    {
        std::recursive_mutex &m;
        explicit StateLock(std::recursive_mutex &x) : m(x)
        {
            if (t_stateDepth == 0 && g_presenterWaiting.load(std::memory_order_relaxed))
            {
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
                while (g_presenterWaiting.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < until)
                    std::this_thread::yield();
            }
            m.lock();
            ++t_stateDepth;
        }
        ~StateLock()
        {
            --t_stateDepth;
            m.unlock();
        }
        StateLock(const StateLock &) = delete;
        StateLock &operator=(const StateLock &) = delete;
    };

    // Marks a sleep of the state lock holder (no-op for threads that do not hold it).
    struct HolderSleep
    {
        const bool holder = t_stateDepth > 0;
        HolderSleep()
        {
            if (holder)
                g_holderAsleep.fetch_add(1u, std::memory_order_seq_cst);
        }
        ~HolderSleep()
        {
            if (holder)
                g_holderAsleep.fetch_add(1u, std::memory_order_seq_cst);
        }
    };

    bool presentNoWait()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_PRESENT_NOWAIT");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-present] %s\n",
                         enabled ? "presentation reads the GS state while the GS feeder sleeps holding it"
                                 : "presentation waits for the GS state lock (PS2X_PRESENT_NOWAIT=0)");
            return enabled;
        }();
        return on;
    }

    // Debugger present event that could not be recorded (state lock busy); main thread only.
    struct PendingPresentEvent
    {
        bool has = false;
        uint32_t displayFbp = 0u, sourceFbp = 0u, width = 0u, height = 0u;
        bool usedPreferred = false;
    };
    PendingPresentEvent g_pendingPresentEvent;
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

    // claude-swgame: PS2X_GS_FRONT_LEAN=0 = as before
    bool frontLeanOn()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GS_FRONT_LEAN");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-front] %s\n", enabled ? "draws are built in the queue (PS2X_GS_FRONT_LEAN=0 = off)"
                                                            : "draws are copied into the queue (PS2X_GS_FRONT_LEAN=0)");
            return enabled;
        }();
        return on;
    }
    const bool g_frontLean = frontLeanOn();
    // Number of this log line, or a number past the limit once all of them are written: no locked add any more.
    inline uint32_t logIndex(std::atomic<uint32_t> &count, uint32_t limit)
    {
        if (g_frontLean && count.load(std::memory_order_relaxed) >= limit)
            return limit;
        return count.fetch_add(1u, std::memory_order_relaxed);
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



void ps2x_gsSetDrawRun(uint64_t run); // GS_CPU_BACKEND.cpp (claude-gsupload)
bool ps2x_gsSpriteDoesNothing(const GSPrimitiveBatch &batch); // claude-swboss
bool ps2x_gsRowSprite(const GSPrimitiveBatch &batch);
int ps2x_gsRowMode();
void ps2x_gsSetSerialCache(void *cache); // claude-gsown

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
            m_uploadCpu.Initialize(vram, vramSize); // claude-gsupload
            m_xferReset.store(true, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_vram = vram;
            m_vramSize = vramSize;
            m_hasMark = false;
            m_latestSlot = -1;
            for (MarkSlot &s : m_slots) // claude-steady
                s.held = false;
            m_heldCount = 0;
            m_prevFb = ~0ull;
        }
        void Reset() override
        {
            drain();
            m_inner->Reset();
            m_uploadCpu.Reset(); // claude-gsupload
            m_feCbp[0] = m_feCbp[1] = 0u; // claude-clutring
            m_clutLive = nullptr; // claude-lean
            for (ClutMemo &m : m_clutMemo)
                m.key = ~0ull;
            m_xferReset.store(true, std::memory_order_relaxed);
            publishTransfer();
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_hasMark = false;
            m_latestSlot = -1;
            for (MarkSlot &s : m_slots) // claude-steady
                s.held = false;
            m_heldCount = 0;
            m_prevFb = ~0ull;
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
            c.at = std::chrono::steady_clock::now(); // claude-steady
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
            pushWith(batch); // claude-swmisc: straight into the queue
        }
        // claude-swgame: what build() returns is made in its place in the queue; after(batch) sees it there
        template <class Build, class After>
        void SubmitBuilt(Build build, After after)
        {
            pushWith(std::in_place, build, after);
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
        // claude-swmisc: what GSCpuBackend::PresentFromLocalMemory does for one display circuit with a 32- or 24-bit buffer,
        // 8 pixels at a time. False = anything else, nothing done.
        static bool presentSimdOn()
        {
            static const bool on = []
            {
                const auto is = [](const char *name, char c) { const char *v = std::getenv(name); return v && v[0] == c; };
                const bool enabled = !is("PS2X_GS_PRESENT_SIMD", '0') && !is("PS2X_GS_PRESENT_FAST", '0') && !is("PS2X_PRESENT_FIELDS", '1') &&
                                     !is("PS2X_BLACK_FALLBACK", '1');
                std::fprintf(stderr, "[gs-present] shown picture %s\n",
                             enabled ? "converted 8 pixels at a time" : "converted by the CPU backend (PS2X_GS_PRESENT_SIMD=0)");
                return enabled;
            }();
            return on;
        }
        static bool presentSimdCheck() // PS2X_GS_PRESENT_SIMD=2
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_PRESENT_SIMD");
                return v && v[0] == '2';
            }();
            return on;
        }
        static bool presentSimd(const std::vector<uint8_t> &vram, const GSPresentationRequest &r, PresentationFrame &out)
        {
            if (!presentSimdOn() || r.hasPreferredSource || vram.size() != 4u * 1024u * 1024u)
                return false;
            const auto setUp = [](uint64_t fb, uint64_t display)
            { return ((fb >> 9) & 0x3Fu) != 0u || ((display >> 32) & 0xFFFu) != 0u || ((display >> 44) & 0x7FFu) != 0u || ((display >> 23) & 0xFu) != 0u; };
            const bool one = (r.pmode & 1u) != 0u && setUp(r.dispfb1, r.display1), two = (r.pmode & 2u) != 0u && setUp(r.dispfb2, r.display2);
            if (one == two)
                return false;
            const uint64_t fb = one ? r.dispfb1 : r.dispfb2, display = one ? r.display1 : r.display2;
            const uint32_t fbp = static_cast<uint32_t>(fb & 0x1FFu), psm = static_cast<uint32_t>((fb >> 15) & 0x1Fu);
            const uint32_t fbwReg = static_cast<uint32_t>((fb >> 9) & 0x3Fu), fbw = fbwReg != 0u ? fbwReg : kHostFrameWidth / 64u;
            const uint32_t x0 = static_cast<uint32_t>((fb >> 32) & 0x7FFu), y0 = static_cast<uint32_t>((fb >> 43) & 0x7FFu);
            uint32_t width = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / (static_cast<uint32_t>((display >> 23) & 0xFu) + 1u);
            uint32_t height = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
            if (psm > 1u || (x0 & 7u) != 0u || width < 64u || height < 64u)
                return false;
            constexpr uint32_t kRows = 512u; // kHostFrameHeight of the CPU backend
            width = std::min(width, kHostFrameWidth);
            height = std::min(height, kRows);
            constexpr size_t stride = kHostFrameWidth * 4u, total = stride * kRows;
            out.pixels.swap(presentSpare());
            if (out.pixels.size() != total)
                out.pixels.assign(total, 0u);
            const __m256i opaque = _mm256_set1_epi32(static_cast<int>(0xFF000000u));
            for (uint32_t y = 0; y < height; ++y)
            {
                uint8_t *dst = out.pixels.data() + y * stride;
                const uint32_t sy = y0 + y;
                for (uint32_t x = 0; x < width; x += 8u)
                {
                    // One row of an 8x8 block: the lower or upper halves of the four 16-byte parts of a 64-byte column.
                    const uint32_t at = GSPSMCT32::addrPSMCT32(fbp << 5u, fbw, x0 + x, sy & ~1u) & 0x3FFFFFu;
                    const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(vram.data() + at));
                    const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(vram.data() + at + 32u));
                    const __m256i q = (sy & 1u) != 0u ? _mm256_unpackhi_epi64(a, b) : _mm256_unpacklo_epi64(a, b);
                    const __m256i p = _mm256_or_si256(_mm256_permute4x64_epi64(q, _MM_SHUFFLE(3, 1, 2, 0)), opaque);
                    if (width - x >= 8u)
                        _mm256_storeu_si256(reinterpret_cast<__m256i *>(dst + x * 4u), p);
                    else
                    {
                        alignas(32) uint8_t last[32];
                        _mm256_store_si256(reinterpret_cast<__m256i *>(last), p);
                        std::memcpy(dst + x * 4u, last, (width - x) * 4u);
                    }
                }
                std::memset(dst + width * 4u, 0, (kHostFrameWidth - width) * 4u);
            }
            std::memset(out.pixels.data() + height * stride, 0, (kRows - height) * stride);
            _mm256_zeroupper();
            out.width = width;
            out.height = height;
            out.displayFbp = out.sourceFbp = fbp;
            out.usedPreferred = false;
            return true;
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
                    // claude-steady: the oldest waiting flip first.
                    int oldestHeld = -1;
                    for (int i = 0; i < kSlots; ++i)
                        if (m_slots[i].held && (oldestHeld < 0 || m_slots[i].seq < m_slots[oldestHeld].seq))
                            oldestHeld = i;
                    m_lastPresentFlip = oldestHeld >= 0;
                    if (oldestHeld >= 0)
                    {
                        slot = oldestHeld;
                        m_slots[slot].held = false;
                        --m_heldCount;
                    }
                    if (slot >= 0)
                    {
                        m_lastPresentSeq = m_slots[slot].seq;
                        m_lastPresentAt = m_slots[slot].at;
                    }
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
                        if (marked.hasPreferredSource && marked.preferredDestFbp != (marked.dispfb1 & 0x1FFu) && marked.preferredDestFbp != (marked.dispfb2 & 0x1FFu))
                            marked.hasPreferredSource = false;
                        if (marked.hasPreferredSource && !s.whole)
                        {
                            // It may lie outside the copied pages: the displayed buffer now, whole copies from here on.
                            marked.hasPreferredSource = false;
                            if (!m_snapWhole.exchange(true, std::memory_order_relaxed))
                                std::fprintf(stderr, "[gs-snap] a picture with another source: all of VRAM is copied from now on\n");
                        }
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
                    ps2x_gsPresentInPlace(true); // claude-presfast: nobody writes a slot with readers
                    try
                    {
                        if (!presentSimd(m_slots[slot].vram, marked, frame))
                            frame = m_slots[slot].present.Present(marked);
                        else if (presentSimdCheck())
                        {
                            static uint64_t compared = 0, differ = 0;
                            const PresentationFrame old = m_slots[slot].present.Present(marked);
                            ++compared;
                            if (old.pixels != frame.pixels || old.width != frame.width || old.height != frame.height || old.displayFbp != frame.displayFbp ||
                                old.sourceFbp != frame.sourceFbp || old.usedPreferred != frame.usedPreferred)
                                ++differ;
                            if (compared % 600u == 0u)
                                std::fprintf(stderr, "[gs-present] CHECK: %llu pictures converted both ways, %llu differ\n", static_cast<unsigned long long>(compared),
                                             static_cast<unsigned long long>(differ));
                        }
                        ps2x_gsPresentInPlace(false);
                    }
                    catch (...)
                    {
                        ps2x_gsPresentInPlace(false);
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
            Command() = default;
            explicit Command(const GSPrimitiveBatch &b) : batch(b) {}
            template <class Build, class After>
            Command(std::in_place_t, Build &build, After &after) : batch(build()) { after(batch); } // claude-swgame: built in place
            Kind kind = Kind::Submit;
            GSPrimitiveBatch batch{};
            GSTex0Reg tex0{};
            GSTexClutReg texclut{};
            GSTransferCommand transfer{};
            std::vector<uint8_t> data;
            uint32_t psm = 0, base = 0, bw = 0, x = 0, y = 0, value = 0;
            uint64_t regs[7]{};
            std::chrono::steady_clock::time_point at{}; // claude-steady: VsyncMark time
        };

        // claude-swgame: the queue is a list of blocks with room for 16 commands. (It was a std::deque: one heap block per command,
        // whose first bytes, a link to the next free one, were still in the cache of the thread that freed it: a cache miss
        // per draw on the GIF thread, and a new table of pointers for every batch.) The blocks are written on the GIF thread and
        // freed on another one; free ones are kept here (claude-cmdpool). PS2X_GS_FRONT_LEAN=0 = blocks of one command.
        class CommandDeque
        {
            struct Block
            {
                Block *next = nullptr;
                uint32_t count = 0u;
            };
            static constexpr size_t kHead = 64u;
            static constexpr uint32_t kRoom = 16u;
            static constexpr size_t kMaxFree = 65536u; // commands
            static_assert(alignof(Command) <= alignof(std::max_align_t) && sizeof(Block) <= kHead);
            static uint32_t room() { return g_frontLean ? kRoom : 1u; }
            static Command *items(Block *b) { return reinterpret_cast<Command *>(reinterpret_cast<unsigned char *>(b) + kHead); }
            struct Free
            {
                std::mutex mutex;
                std::vector<Block *> blocks;
            };
            static Free &freeBlocks()
            {
                static Free *f = new Free; // never freed: threads may end after it
                return *f;
            }
            static bool reuse()
            {
                static const bool e = []
                {
                    const char *v = std::getenv("PS2X_GS_CMD_POOL");
                    const bool enabled = !(v && v[0] == '0');
                    std::fprintf(stderr, "[gs-pool] drawing commands of %zu bytes, %u per block: %s\n", sizeof(Command), room(),
                                 enabled ? "blocks are reused (PS2X_GS_CMD_POOL=0 = off)" : "a new heap block each (PS2X_GS_CMD_POOL=0)");
                    return enabled;
                }();
                return e;
            }
            static Block *take()
            {
                if (reuse())
                {
                    Free &f = freeBlocks();
                    std::lock_guard<std::mutex> lock(f.mutex);
                    if (!f.blocks.empty())
                    {
                        Block *b = f.blocks.back();
                        f.blocks.pop_back();
                        return ::new (static_cast<void *>(b)) Block;
                    }
                }
                return ::new (::operator new(kHead + room() * sizeof(Command))) Block;
            }

        public:
            CommandDeque() = default;
            CommandDeque(CommandDeque &&o) noexcept { swap(o); }
            CommandDeque &operator=(CommandDeque &&o) noexcept
            {
                if (this != &o)
                {
                    clear();
                    swap(o);
                }
                return *this;
            }
            CommandDeque(const CommandDeque &) = delete;
            CommandDeque &operator=(const CommandDeque &) = delete;
            ~CommandDeque() { clear(); }

            void swap(CommandDeque &o) noexcept
            {
                std::swap(m_first, o.m_first);
                std::swap(m_last, o.m_last);
                std::swap(m_size, o.m_size);
            }
            bool empty() const { return m_size == 0u; }
            size_t size() const { return m_size; }

            template <class... T>
            void emplace_back(T &&...c)
            {
                if (!m_last || m_last->count == room())
                {
                    Block *b = take();
                    (m_last ? m_last->next : m_first) = b;
                    m_last = b;
                }
                ::new (static_cast<void *>(items(m_last) + m_last->count)) Command(std::forward<T>(c)...);
                ++m_last->count;
                ++m_size;
            }

            void clear() noexcept
            {
                Block *b = m_first;
                m_first = m_last = nullptr;
                m_size = 0u;
                while (b)
                {
                    Block *some[32];
                    size_t n = 0u;
                    for (; b && n < 32u; b = b->next)
                    {
                        for (uint32_t i = 0u; i < b->count; ++i)
                            items(b)[i].~Command();
                        some[n++] = b;
                    }
                    size_t kept = 0u;
                    if (reuse())
                    {
                        Free &f = freeBlocks();
                        std::lock_guard<std::mutex> lock(f.mutex);
                        for (; kept < n && f.blocks.size() * room() < kMaxFree; ++kept)
                            f.blocks.push_back(some[kept]);
                    }
                    for (; kept < n; ++kept)
                        ::operator delete(some[kept]);
                }
            }

            struct iterator
            {
                Block *block;
                uint32_t at;
                Command &operator*() const { return items(block)[at]; }
                iterator &operator++()
                {
                    if (++at == block->count)
                    {
                        block = block->next;
                        at = 0u;
                    }
                    return *this;
                }
                bool operator==(const iterator &o) const { return block == o.block && at == o.at; }
            };
            iterator begin() const { return {m_first, 0u}; }
            iterator end() const { return {nullptr, 0u}; }

        private:
            Block *m_first = nullptr, *m_last = nullptr;
            size_t m_size = 0u;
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
            pushWith(std::move(c));
        }
        template <class... T>
        void pushWith(T &&...c)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_queue.size() >= maxQueued())
            {
                HolderSleep asleep; // claude-present
                m_spaceCv.wait(lock, [this] { return m_queue.size() < maxQueued(); });
            }
            m_queue.emplace_back(std::forward<T>(c)...);
            ++m_submitted;
            if (m_queue.size() == 1u)
                m_workCv.notify_one();
        }

        void drain() const
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            const uint64_t target = m_submitted;
            if (m_completed < target)
            {
                HolderSleep asleep; // claude-present
                m_doneCv.wait(lock, [this, target] { return m_completed >= target; });
            }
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

        // claude-show: the pages (8 KB) the two display circuits can read, at most: first and count each.
        // False = copy everything (it would wrap, or PS2X_GS_SNAP_ALL=1).
        static bool displayPages(const uint64_t (&regs)[7], uint32_t totalPages, std::array<std::pair<uint32_t, uint32_t>, 2> &out)
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_ALL");
                const char *b = std::getenv("PS2X_BLACK_FALLBACK"); // reads other buffers too
                const bool r = !(v && v[0] == '1') && !(b && b[0] == '1');
                std::fprintf(stderr, "[gs-snap] copied for the window: %s\n", r ? "the displayed buffers (PS2X_GS_SNAP_ALL=1 = all of VRAM)" : "all of VRAM");
                return r;
            }();
            out = {};
            if (!on)
                return false;
            for (uint32_t i = 0; i < 2u; ++i)
            {
                if (((regs[0] >> i) & 1u) == 0u) // PMODE.EN1, EN2
                    continue;
                const uint64_t fb = regs[2u + i * 2u], display = regs[3u + i * 2u];
                uint32_t fbw = static_cast<uint32_t>((fb >> 9) & 0x3Fu);
                fbw = fbw != 0u ? fbw : 10u;
                const uint32_t x0 = static_cast<uint32_t>((fb >> 32) & 0x7FFu), y0 = static_cast<uint32_t>((fb >> 43) & 0x7FFu);
                const uint32_t w = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / (static_cast<uint32_t>((display >> 23) & 0xFu) + 1u);
                uint32_t rows = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
                if (w < 64u || rows < 64u || rows > 512u)
                    rows = 512u; // as decodeDisplaySize
                // 32 rows to a page (16-bit pages have 64), and as far right as 640 pixels.
                const uint32_t count = fbw * ((y0 + rows + 31u) / 32u) + (x0 + 640u) / 64u + 1u;
                const uint32_t first = static_cast<uint32_t>(fb & 0x1FFu);
                if (first + count > totalPages)
                    return false;
                out[i] = {first, count};
            }
            return true;
        }

        // rasterLock: false in the ring, where no draw or upload can overlap it.
        void takeVsyncSnapshotSlots(const Command &c, bool takeRasterLock = true)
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
                // claude-steady: a slot nobody reads that is not the newest and holds no waiting
                // flip; if every such slot holds one, the oldest waiting flip is dropped.
                const auto pick = [&]
                {
                    int best = -1;
                    for (int i = 0; i < kSlots; ++i)
                    {
                        if (i == m_latestSlot || m_slots[i].readers != 0u)
                            continue;
                        if (!m_slots[i].held)
                            return i;
                        if (best < 0 || m_slots[i].seq < m_slots[best].seq)
                            best = i;
                    }
                    return best;
                };
                m_slotCv.wait(lock, [&] { return pick() >= 0; });
                target = pick();
                MarkSlot &s = m_slots[target];
                if (s.held)
                {
                    s.held = false;
                    --m_heldCount;
                    ++m_flipDrops;
                }
                if (s.vram.size() != size)
                {
                    s.vram.assign(size, 0u);
                    s.ready = false;
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            MarkSlot &s = m_slots[target];
            {
                std::unique_lock<std::mutex> rasterLock(m_cpu->RasterMutex(), std::defer_lock);
                if (takeRasterLock)
                    rasterLock.lock();
                std::array<std::pair<uint32_t, uint32_t>, 2> pages;
                s.whole = m_snapWhole.load(std::memory_order_relaxed) || !displayPages(c.regs, size / 8192u, pages);
                if (s.whole)
                    copyVram(s.vram.data(), vram, size);
                else
                {
                    if (pages[0].first == pages[1].first) // both circuits usually show the same buffer
                    {
                        pages[0].second = std::max(pages[0].second, pages[1].second);
                        pages[1].second = 0u;
                    }
                    for (const auto &[first, count] : pages)
                        if (count != 0u)
                            std::memcpy(s.vram.data() + first * 8192u, vram + first * 8192u, count * 8192u);
                }
            }
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(s.regs));
            const auto t2 = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_vram && m_vramSize == size)
                {
                    m_latestSlot = target;
                    m_hasMark = true;
                    // claude-steady: a changed display buffer is a flip; keep it for the window.
                    const uint64_t fb = (c.regs[2] & 0x1FFull) | ((c.regs[4] & 0x1FFull) << 9);
                    s.seq = ++m_snapSeq;
                    s.at = c.at;
                    s.held = flipQueue() && m_prevFb != ~0ull && fb != m_prevFb;
                    if (s.held)
                        ++m_heldCount;
                    m_prevFb = fb;
                }
            }
            m_slotCv.notify_all(); // claude-show: the window thread may wait for it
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
                clutMirror(c.tex0); // claude-clutring
                m_inner->LoadClut(c.tex0, c.texclut);
                break;
            case Kind::BeginTransfer:
                m_inner->BeginTransfer(c.transfer);
                publishTransfer();
                break;
            case Kind::UploadImage:
            {
                std::lock_guard<std::mutex> lock(m_uploadMutex); // claude-gsupload: one upload at a time (UploadPool)
                m_inner->UploadImage(c.data.empty() ? nullptr : c.data.data(), static_cast<uint32_t>(c.data.size()));
            }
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
        static_assert(sizeof(PageMask) == 64u);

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

        // claude-swring: pages up to column lastCol of row lastRow. Columns past the buffer's width go on in the next row's
        // pages (PixelStorageTraits::PageId), so the last row can end after the pages bufferPageCount knows.
        static int reachOn()
        {
            static const int on = []
            {
                const char *v = std::getenv("PS2X_GS_REACH");
                const int mode = v && v[0] >= '0' && v[0] <= '7' ? v[0] - '0' : 7;
                std::fprintf(stderr, "[gs-reach] pages past the width of a buffer are %s\n",
                             mode ? "waited for too (PS2X_GS_REACH=0 = as before)" : "left out (PS2X_GS_REACH=0)");
                return mode;
            }();
            return on;
        }
        static uint32_t reachPageCount(int part, uint32_t psm, uint32_t bw, uint32_t lastCol, uint32_t lastRow)
        {
            const uint32_t pages = bufferPageCount(psm, bw, lastRow);
            uint32_t pw = 64u, ph = 32u;
            pageSize(psm, pw, ph);
            const uint32_t reach = (lastRow / ph) * ((std::max<uint32_t>(bw, 1u) * 64u) / pw) + lastCol / pw + 1u;
            if (reach <= pages || (reachOn() & part) == 0)
                return pages;
            return reach;
        }
        // Can the draw reach columns past the width of its frame buffer? Games draw small pictures with the scissor of the whole
        // screen, so the corners decide (with one pixel of margin).
        static bool edgeOn()
        {
            static const char *const v = std::getenv("PS2X_GS_EDGE");
            return !(v && v[0] == '0');
        }
        static bool pastWidth(const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            const int width = static_cast<int>(std::max<uint32_t>(ctx.frame.fbw, 1u)) * 64;
            if (ctx.scissor.x1 < width || (reachOn() & 2) == 0)
                return false;
            if (b.state.prim.type == GS_PRIM_SPRITE && b.vertexCount >= 2u && edgeOn())
            {
                const float ax = b.vertices[0].x, bx = b.vertices[1].x;
                if (!(std::fabs(ax) < 65536.0f && std::fabs(bx) < 65536.0f))
                    return true;
                const int ofx = static_cast<int>(ctx.xyoffset.ofx >> 4), x0 = static_cast<int>(ax) - ofx, x1 = static_cast<int>(bx) - ofx;
                return std::min(x0, x1) + std::max(1, std::abs(x1 - x0)) > width;
            }
            const float edge = static_cast<float>(width - 1 + (ctx.xyoffset.ofx >> 4));
            for (uint32_t i = 0; i < b.vertexCount && i < b.vertices.size(); ++i)
                if (!(b.vertices[i].x < edge))
                    return true;
            return false;
        }
        static uint32_t targetPageCount(uint32_t psm, const GSPrimitiveBatch &b, uint32_t lastRow)
        {
            const auto &ctx = b.state.context;
            return pastWidth(b) ? reachPageCount(2, psm, ctx.frame.fbw, static_cast<uint32_t>(ctx.scissor.x1), lastRow)
                                : bufferPageCount(psm, ctx.frame.fbw, lastRow);
        }
        // The last texel column wrapping can reach.
        static uint32_t textureLastCol(const GSTex0Reg &tex, uint64_t clamp)
        {
            const uint32_t last = (1u << std::min<uint32_t>(tex.tw, 10u)) - 1u, wrapU = static_cast<uint32_t>(clamp & 3u);
            const uint32_t minU = static_cast<uint32_t>((clamp >> 4) & 0x3FFu), maxU = static_cast<uint32_t>((clamp >> 14) & 0x3FFu);
            return wrapU == 2u ? std::max(last, maxU) : wrapU == 3u ? std::max(last, minU | maxU) : last;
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
                if (anyPages(plan.dirty, ctx.frame.fbp, targetPageCount(ctx.frame.psm, b, lastRow)) ||
                    (touchesZ(ctx) && anyPages(plan.dirty, ctx.zbuf.zbp, targetPageCount(ctx.zbuf.psm, b, lastRow))))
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
                const uint32_t count = reachPageCount(4, tex.psm, bw, textureLastCol(tex, clamp), height - 1u) + 1u;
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
                count = reachPageCount(4, c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cou * 16u + 255u, c.texclut.cov) + 1u;
            return anyPages(plan.dirty, static_cast<uint32_t>(c.tex0.cbp) >> 5, count);
        }

        static void addToPlan(PagePlan &plan, const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            plan.hasTarget = true;
            plan.frameKey = (static_cast<uint64_t>(ctx.frame.fbp) << 24) | (static_cast<uint64_t>(ctx.frame.fbw) << 8) | ctx.frame.psm;
            plan.zbufKey = (static_cast<uint64_t>(ctx.zbuf.zbp) << 8) | ctx.zbuf.psm;
            const uint32_t lastRow = static_cast<uint32_t>(std::max<int>(ctx.scissor.y1, 0));
            const uint32_t framePages = targetPageCount(ctx.frame.psm, b, lastRow);
            markPages(plan.dirty, ctx.frame.fbp, framePages);
            if (ctx.frame.psm != GS_PSM_CT24)
                markPages(plan.dirty32, ctx.frame.fbp, framePages);
            if (touchesZ(ctx))
            {
                const uint32_t zPages = targetPageCount(ctx.zbuf.psm, b, lastRow);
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
            static const bool ownzOld = []
            {
                const char *v = std::getenv("PS2X_GS_OWNZ_OLD");
                return v && v[0] == '1';
            }();
            const auto &ctx = b.state.context;
            // claude-ownz: only pages the draw writes can change under its texture reads. Depth is not
            // written with ZMSK, or when the alpha test never passes and a failing pixel keeps its depth.
            if (!ownzOld && (ctx.zbuf.zmask ||
                             ((ctx.test & 1u) != 0u && ((ctx.test >> 1) & 7u) == 0u && ((ctx.test >> 12) & 3u) != 2u)))
            {
                own.dirty = {};
                own.dirty32 = {};
                const uint32_t lastRow = static_cast<uint32_t>(std::max<int>(ctx.scissor.y1, 0));
                const uint32_t framePages = targetPageCount(ctx.frame.psm, b, lastRow);
                markPages(own.dirty, ctx.frame.fbp, framePages);
                if (ctx.frame.psm != GS_PSM_CT24)
                    markPages(own.dirty32, ctx.frame.fbp, framePages);
            }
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
            SetThreadDescription(GetCurrentThread(), L"GSHelper");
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
            uint64_t stolenStrips = 0; // claude-menusprite: strips the GS thread drew at fences
            uint64_t runs = 0, parallelDraws = 0, serialOwnTarget = 0, ownShard = 0;
            uint64_t joinTarget = 0, joinTexture = 0, joinCommand = 0, joinFull = 0;
            uint64_t joinByKind[8]{};
            uint64_t overlapped = 0;       // async: commands run while draws were queued
            uint64_t clutSkip = 0;         // claude-clutring: CLUT loads that read nothing, run without a wait
            uint64_t clutFwd = 0;          // claude-clutring: palettes taken from an upload, no wait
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
                      << " ownShard=" << m_stats.ownShard
                      << " joins: target=" << m_stats.joinTarget
                      << " texture=" << m_stats.joinTexture
                      << " small=" << m_stats.smallRuns
                      << " stolen=" << m_stats.stolenStrips
                      << " command=" << m_stats.joinCommand
                      << " full=" << m_stats.joinFull
                      << " byKind(clut,xfer,upload,texflush,writevram,vsync)="
                      << m_stats.joinByKind[1] << "," << m_stats.joinByKind[2] << "," << m_stats.joinByKind[3] << ","
                      << m_stats.joinByKind[4] << "," << m_stats.joinByKind[5] << "," << m_stats.joinByKind[6]
                      << " async: overlapped=" << m_stats.overlapped << " clutskip=" << m_stats.clutSkip << " clutfwd=" << m_stats.clutFwd << " memo=" << m_clutMemoHits << " same=" << m_clutSame << " fwdwhy=" << m_fwdWhy[0] << "," << m_fwdWhy[1] << "," << m_fwdWhy[2] << "," << m_fwdWhy[3] << "," << m_fwdWhy[4] << "," << m_fwdWhy[5] << "," << m_fwdWhy[6] << "," << m_fwdWhy[7] << "," << m_fwdWhy[8] << " fwdskip=" << m_fwdSkip << " fwdpartial=" << m_fwdPartial << " clutcheck=" << m_clutChecks << "/" << m_clutBad << " deferred=" << m_stats.deferredBatches
                      << " fences(draw,target,command,unknown,gpu,batch)=" << m_stats.fenceByReason[0] << ","
                      << m_stats.fenceByReason[1] << "," << m_stats.fenceByReason[2] << "," << m_stats.fenceByReason[3] << ","
                      << m_stats.fenceByReason[4] << "," << m_stats.fenceByReason[5]
                      << " ms: fence(draw,target,command,unknown,gpu,batch)=" << int(m_stats.fenceSec[0] * 1000) << "," << int(m_stats.fenceSec[1] * 1000) << ","
                      << int(m_stats.fenceSec[2] * 1000) << "," << int(m_stats.fenceSec[3] * 1000) << "," << int(m_stats.fenceSec[4] * 1000) << ","
                      << int(m_stats.fenceSec[5] * 1000) << " ring=" << int(m_stats.ringSec * 1000) << " gpu=" << int(m_stats.gpuSec * 1000)
                      << " upload=" << int(m_stats.uploadSec * 1000) << " serial=" << int(m_stats.serialSec * 1000) << " clut=" << int(m_stats.clutSec * 1000)
                      << " batchwait=" << int(m_stats.idleSec * 1000) << " batchwork=" << int(m_stats.busySec * 1000)
                      << " ring(upload,gpu,snap,barrier)=" << m_opCount[1] << "," << m_opCount[2] << "," << m_opCount[3] << "," << m_opCount[4]
                      << " ms=" << m_opNs[1].exchange(0) / 1000000 << "," << m_opNs[2].exchange(0) / 1000000 << "," << m_opNs[3].exchange(0) / 1000000
                      << " snap=" << m_snapCount << "/" << int(m_snapCopySec * 1000) << "/" << int(m_snapLockSec * 1000) << std::endl;
            m_stats = {};
            for (uint64_t &v : m_opCount)
                v = 0;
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

        // claude-wake: a helper with nothing to do sleeps at once, and new work wakes only as many as can use it.
        // PS2X_GS_WAKE=0 = every run wakes them all, and they spin before they sleep (PS2X_GS_SPIN, PS2X_GS_BLOCK_SPIN).
        static bool wakeFew()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_WAKE");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-wake] waking only the drawing helpers needed %s, strips of %d rows\n",
                             enabled ? "on" : "off (PS2X_GS_WAKE=0)", 1 << asyncBandShift());
                return enabled;
            }();
            return on;
        }

        static int helperSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : wakeFew() ? 0 : 256;
            }();
            return n;
        }

        static constexpr uint32_t kStrips = 32;

        // claude-gsupload
        enum class RingOp : uint8_t { None, Upload, Gpu, Snap, Barrier, Own };
        struct PostedRun;
        static bool ringOps()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_RING_OPS");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ring] uploads, GPU sprites and snapshots that clash with queued draws %s\n",
                             enabled ? "go to the helpers in order" : "wait on the GS thread (PS2X_GS_RING_OPS=0)");
                return enabled;
            }();
            return on;
        }
        // claude-gsown
        static bool ownRing()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_OWN_RING");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-own] draws that read their own target %s\n",
                             enabled ? "go to the helpers in order" : "wait on the GS thread (PS2X_GS_OWN_RING=0)");
                return enabled;
            }();
            return on && ringOps();
        }
        static int blockSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_BLOCK_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : wakeFew() ? 0 : 2000;
            }();
            return n;
        }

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
#ifdef LEAN_AB
            if (leanOn())
#endif
            {
                // claude-lean
                const __m128i *x = reinterpret_cast<const __m128i *>(a.data()), *y = reinterpret_cast<const __m128i *>(b.data());
                const __m128i p = _mm_and_si128(_mm_loadu_si128(x), _mm_loadu_si128(y));
                const __m128i q = _mm_and_si128(_mm_loadu_si128(x + 1), _mm_loadu_si128(y + 1));
                const __m128i r = _mm_and_si128(_mm_loadu_si128(x + 2), _mm_loadu_si128(y + 2));
                const __m128i t = _mm_and_si128(_mm_loadu_si128(x + 3), _mm_loadu_si128(y + 3));
                const __m128i any = _mm_or_si128(_mm_or_si128(p, q), _mm_or_si128(r, t));
                return _mm_testz_si128(any, any) == 0;
            }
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
            count = reachPageCount(4, tex.psm, bw, textureLastCol(tex, clamp), height - 1u) + 1u;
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
            // claude-lean: floor and ceil of values within 1e6 + 4096
            const double dLo = lo - ofy, dHi = hi - ofy;
            long long minY = static_cast<long long>(dLo), maxY = static_cast<long long>(dHi);
            minY -= static_cast<double>(minY) > dLo ? 2 : 1;
            maxY += static_cast<double>(maxY) < dHi ? 2 : 1;
            minY = std::clamp<long long>(minY, sy0, sy1);
            maxY = std::clamp<long long>(maxY, sy0, sy1);
            const int shift = asyncBandShift();
            const long long s0 = minY >> shift, s1 = maxY >> shift;
            if (s1 - s0 >= static_cast<long long>(kStrips) - 1)
                return ~0u;
            // claude-lean: s1 - s0 + 1 (1 to 31) bits from bit s0 % 32 on, going round
            static_assert(kStrips == 32u);
            return _rotl((1u << static_cast<uint32_t>(s1 - s0 + 1)) - 1u, static_cast<int>(s0 & 31));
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
        // Returns whether it got anywhere (a strip can be held up by ring work other strips have yet
        // to reach, or that another thread is doing).
        // held: the ring work that stopped it; left alone when nothing did.
        bool drawStrip(uint32_t s, GSMem::TexturePageCache &cache, uint64_t *held = nullptr)
        {
            uint64_t r = m_stripDone[s].load(std::memory_order_acquire);
            const uint64_t start = r;
            for (;;)
            {
                const uint64_t posted = m_posted.load(std::memory_order_acquire);
                if (r >= posted)
                    return r != start;
                PostedRun &run = m_ring[r % kRingSize];
                if (run.op != RingOp::None && run.opState.load(std::memory_order_acquire) != 2u && !doRingOp(run, r))
                {
                    if (held)
                        *held = r;
                    return r != start;
                }
                const uint32_t bit = 1u << s;
                if (run.stripUnion & bit)
                {
                    // Texture pages may have changed between runs (uploads).
                    cache.Invalidate();
                    ps2x_gsSetDrawRun(r + 1u);
                    try
                    {
                        for (const RunDraw &d : run.draws)
                            if (d.strips & bit)
                                m_cpu->DrawRowsUnlocked(*d.batch, s, kStrips, &cache, run.cluts[d.clut].data());
                    }
                    catch (...)
                    {
                    }
                    ps2x_gsSetDrawRun(0u);
                }
                ++r;
                m_stripDone[s].store(r, std::memory_order_seq_cst);
                if (m_fenceWaiting.load(std::memory_order_seq_cst))
                    m_stripDone[s].notify_all();
                // claude-swmisc: the last strip of what the GS thread sleeps for wakes it (sleepDone).
                const uint64_t want = m_doneWant.load(std::memory_order_seq_cst);
                if (r >= want && r - 1u < want && allDone(want))
                {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex); // it is asleep now, or has yet to look
                    }
                    m_workCv.notify_one();
                }
            }
        }

        // claude-swring: PS2X_GS_CHAIN=0 = the strips stop at every piece of ring work, also when more follows directly.
        static bool chainOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CHAIN");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ring] ring work that follows ring work is done %s\n",
                             enabled ? "in the same go" : "one at a time (PS2X_GS_CHAIN=0)");
                return enabled;
            }();
            return on;
        }

        // Ring work at index r: true once done. Only the thread that finds every strip there does it.
        bool doRingOp(PostedRun &run, uint64_t r)
        {
            for (uint32_t s = 0; s < kStrips; ++s)
                if (m_stripDone[s].load(std::memory_order_seq_cst) < r)
                    return false;
            uint32_t expected = 0u;
            if (!run.opState.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel))
                return expected == 2u;
            runRingOp(run);
            // claude-swring: no strip can pass r before its state says done, so the ring work posted directly after it has every strip
            // there as well and is nobody else's. Each state is set before r's, so the strips go through all of it without a stop.
            uint64_t last = r;
            if (chainOn())
                while (last + 1u < m_posted.load(std::memory_order_seq_cst) && last - r < kRingSize / 2u)
                {
                    PostedRun &next = m_ring[(last + 1u) % kRingSize];
                    if (next.op == RingOp::None)
                        break;
                    runRingOp(next);
                    next.opState.store(2u, std::memory_order_seq_cst);
                    ++last;
                }
            // Counted first: once the state says done, strips can finish later runs and their slots can be filled again.
            const uint32_t need = wakeFew() ? needFrom(last + 1u) : 0u;
            run.opState.store(2u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
            return true;
        }
        void runRingOp(PostedRun &run)
        {
            const auto t0 = std::chrono::steady_clock::now();
            try
            {
                switch (run.op)
                {
                case RingOp::Upload:
                {
                    std::lock_guard<std::mutex> lock(m_uploadMutex);
                    if (run.begin)
                        m_uploadCpu.BeginTransfer(run.transfer);
                    const std::vector<uint8_t> &d = run.cmd->data;
                    m_uploadCpu.UploadImage(d.empty() ? nullptr : d.data(), static_cast<uint32_t>(d.size()));
                    break;
                }
                case RingOp::Gpu:
                {
                    std::lock_guard<std::mutex> lock(m_gpuMutex);
                    submitGpuSprites(run.sprites);
                    break;
                }
                case RingOp::Snap:
                    takeVsyncSnapshotSlots(*run.cmd, false);
                    break;
                case RingOp::Own:
                {
                    std::lock_guard<std::mutex> lock(m_gpuMutex);
                    if (run.begin) // TEXFLUSH or a CLUT load since the last one
                        m_ownCache.Invalidate();
                    ps2x_gsSetSerialCache(&m_ownCache);
                    try
                    {
                        m_cpu->DrawRowsUnlocked(run.cmd->batch, 0u, 1u, nullptr, run.cluts[0].data());
                    }
                    catch (...)
                    {
                        ps2x_gsSetSerialCache(nullptr);
                        throw;
                    }
                    ps2x_gsSetSerialCache(nullptr);
                    break;
                }
                default:
                    break;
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
            m_opNs[static_cast<int>(run.op)].fetch_add(static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                std::memory_order_relaxed);
        }
        // The most helpers that can work on a run at once: its strips, and few when it is small.
        static uint32_t needOf(const PostedRun &run)
        {
            if (run.op != RingOp::None)
                return 1u;
            uint32_t work = 0;
            for (const RunDraw &d : run.draws)
                work += static_cast<uint32_t>(_mm_popcnt_u32(d.strips));
            return std::min({1u + work / 8u, static_cast<uint32_t>(_mm_popcnt_u32(run.stripUnion)) + 1u, 16u});
        }
        // ... on the runs posted from r on. Finished ring work lets the strips go on with those.
        uint32_t needFrom(uint64_t r)
        {
            uint32_t need = 1u;
            for (const uint64_t end = m_posted.load(std::memory_order_seq_cst); r < end && need < 8u; ++r)
                need = std::max(need, needOf(m_ring[r % kRingSize]));
            return need;
        }
        // Whoever is awake looks at m_wake before going to sleep, so nothing new is missed.
        void wakeSome(uint32_t need)
        {
            if (need >= m_helpers.size())
            {
                wakeHelpers();
                return;
            }
            m_wake.fetch_add(1u, std::memory_order_seq_cst);
            while (need--)
                m_wake.notify_one();
        }
        void wakeHelpers()
        {
            m_wake.fetch_add(1u, std::memory_order_seq_cst);
            m_wake.notify_all();
        }

        void asyncHelperLoop(uint32_t k, uint32_t n)
        {
            ps2x_prof::registerCurrentThread("gshelper");
            SetThreadDescription(GetCurrentThread(), L"GSHelper");
            GSMem::TexturePageCache &cache = m_textureCaches[k];
            const uint32_t first = (k * kStrips) / std::max<uint32_t>(n, 1u);
            for (;;)
            {
                const uint64_t wake = m_wake.load(std::memory_order_seq_cst);
                bool pending = false, blocked = false;
                uint64_t heldAt = ~0ull;
                for (uint32_t i = 0; i < kStrips; ++i)
                {
                    const uint32_t s = (first + i) & (kStrips - 1);
                    for (uint64_t at; (at = m_stripDone[s].load(std::memory_order_acquire)) < m_posted.load(std::memory_order_acquire);)
                    {
                        // Stopped by the same ring work as an earlier strip: whoever brings the last strip there does it.
                        if (at == heldAt)
                            break;
                        bool expected = false;
                        if (!m_stripBusy[s].compare_exchange_strong(expected, true, std::memory_order_acq_rel))
                            break; // another helper has it, and re-checks after letting go
                        uint64_t held = ~0ull;
                        const bool moved = drawStrip(s, cache, &held);
                        m_stripBusy[s].store(false, std::memory_order_seq_cst);
                        if (!moved)
                        {
                            // Nothing new: posted in between, or held up by ring work.
                            blocked = true;
                            if (wakeFew())
                                heldAt = held;
                            break;
                        }
                        pending = true;
                    }
                }
                if (pending)
                    continue;
                if (m_asyncStop.load(std::memory_order_acquire))
                    return;
                uint64_t now = m_wake.load(std::memory_order_seq_cst);
                for (int spin = 0, limit = blocked ? std::max(blockSpin(), helperSpin()) : helperSpin(); now == wake && spin < limit; ++spin)
                {
                    _mm_pause();
                    now = m_wake.load(std::memory_order_acquire);
                }
                if (now == wake)
                    m_wake.wait(wake, std::memory_order_seq_cst);
            }
        }

        // claude-menusprite: PS2X_GS_FENCE_STEAL=0 = the GS thread only waits at fences (old).
        static bool fenceSteal()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FENCE_STEAL");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-steal] GS thread draws waiting strips at fences %s\n",
                             enabled ? "on" : "off (PS2X_GS_FENCE_STEAL=0)");
                return enabled;
            }();
            return on;
        }

        // claude-swmisc: PS2X_GS_IDLE_WAIT=0 = the GS thread polls when it is out of commands, and waits strip by strip.
        static bool idleWaitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_IDLE_WAIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-idle] the GS thread %s\n",
                             enabled ? "sleeps when it has nothing to do" : "polls when it is out of commands (PS2X_GS_IDLE_WAIT=0)");
                return enabled;
            }();
            return on;
        }
        // PS2X_GS_RING_WAIT=1: the waits for a free ring slot and for all draws too (off: no gain in the game).
        static bool ringWaitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_RING_WAIT");
                return idleWaitOn() && v && v[0] == '1';
            }();
            return on;
        }
        // Times the GS thread asks before it sleeps when out of commands (PS2X_GS_IDLE_SPIN, 64 pauses each).
        static int idleSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_IDLE_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 0;
            }();
            return n;
        }
        // Looks at the helpers before sleeping (PS2X_GS_FENCE_SPIN, 32 pauses each).
        static int fenceSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_FENCE_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 8;
            }();
            return n;
        }
        // Has every strip finished the first 'target' runs? The first one that has not ends the search.
        bool allDone(uint64_t target) const
        {
            for (uint32_t s = 0; s < kStrips; ++s)
                if (m_stripDone[s].load(std::memory_order_seq_cst) < target)
                    return false;
            return true;
        }
        // GS thread: sleeps until they have; with orQueue also until there are commands again or the thread is to stop.
        // The helper that finishes the last strip sees m_doneWant, or this thread sees the strip finished (both seq_cst).
        void sleepDone(uint64_t target, bool orQueue)
        {
            m_doneWant.store(target, std::memory_order_seq_cst);
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_workCv.wait(lock, [&] { return (orQueue && (m_stop || !m_queue.empty())) || allDone(target); });
            }
            m_doneWant.store(~uint64_t{0}, std::memory_order_seq_cst);
        }
        // Free slots a full ring is left with before the GS thread goes on (PS2X_GS_RING_FREE).
        static uint64_t ringFree()
        {
            static const uint64_t n = []
            {
                const char *v = std::getenv("PS2X_GS_RING_FREE");
                return static_cast<uint64_t>(v && *v ? std::clamp(std::atoi(v), 1, 32) : 4);
            }();
            return n;
        }
        // The next ring slot is free. A full ring: until ringFree() are, the helpers have the other runs to go on with.
        void waitSlot(uint64_t index)
        {
            const uint64_t need = index - kRingSize + 1u;
            if (!ringWaitOn())
                waitDone(need);
            else if (!allDone(need))
                waitDone(need + ringFree() - 1u);
        }

        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
            if (fenceSteal() && !m_helpers.empty())
            {
                // claude-menusprite: draw strips no helper has taken yet (as a helper would).
                bool left = false;
                for (uint32_t s = 0; s < kStrips; ++s)
                {
                    if (m_stripDone[s].load(std::memory_order_acquire) >= target)
                        continue;
                    bool expected = false;
                    if (!m_stripBusy[s].compare_exchange_strong(expected, true, std::memory_order_acq_rel))
                        continue;
                    drawStrip(s, m_stealCache);
                    m_stripBusy[s].store(false, std::memory_order_seq_cst);
                    // Held up by ring work: a helper may have passed this strip over while we had it.
                    if (m_stripDone[s].load(std::memory_order_seq_cst) < m_posted.load(std::memory_order_relaxed))
                        left = true;
                    ++m_stats.stolenStrips;
                }
                if (left)
                    wakeHelpers();
            }
            if (ringWaitOn())
            {
                for (int spin = 0; spin < fenceSpin(); ++spin)
                {
                    if (allDone(target))
                        return;
                    for (int i = 0; i < 32; ++i)
                        _mm_pause();
                }
                sleepDone(target, false);
                return;
            }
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

        // claude-gsupload: the next ring slot, free to fill.
        PostedRun &freeSlot(uint64_t index)
        {
            if (index >= kRingSize)
            {
                const auto t0 = std::chrono::steady_clock::now();
                waitSlot(index);
                m_stats.ringSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            return m_ring[index % kRingSize];
        }
        // Posts ring work that every draw queued so far comes before and every later draw after.
        // f: the pages it touches (checked against commands the GS thread runs itself).
        template <class Fill>
        void postOp(RingOp op, const Footprint &f, Fill &&fill)
        {
            postRun();
            const uint64_t index = m_posted.load(std::memory_order_relaxed);
            PostedRun &slot = freeSlot(index);
            slot.draws.clear();
            slot.cluts.clear();
            slot.stripUnion = 0;
            slot.op = op;
            slot.opState.store(0u, std::memory_order_relaxed);
            fill(slot);
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(1u);
            else
                wakeHelpers();
            ++m_opCount[static_cast<int>(op)];
            ++m_ringOpsPosted; // claude-lean
            Epoch e{index + 1u, m_q, m_q};
            orInto(e.f.w, f.w);
            orInto(e.f.w32, f.w32);
            orInto(e.f.rFull, f.rFull);
            orInto(e.f.rHigh, f.rHigh);
            m_epochs.push_back(e);
            clearQueued();
        }
        static bool footConflicts(const Footprint &f, const Footprint &q)
        {
            return overlaps(f.rFull, q.w) || overlaps(f.rHigh, q.w32) || overlaps(f.w, q.rFull) ||
                   overlaps(f.w32, q.rHigh) || overlaps(f.w, q.w);
        }
        // How many runs every strip has passed.
        uint64_t doneRuns() const
        {
            uint64_t done = ~0ull;
            for (uint32_t s = 0; s < kStrips; ++s)
                done = std::min(done, m_stripDone[s].load(std::memory_order_seq_cst));
            return done;
        }
        // Forgets posted work the helpers have finished.
        void refreshDone()
        {
            const uint64_t done = doneRuns();
            while (!m_epochs.empty() && m_epochs.front().end <= done)
                m_epochs.pop_front();
            const uint64_t posted = m_posted.load(std::memory_order_relaxed);
            if (m_run.empty() && done >= posted)
            {
                m_fenced = posted;
                clearQueued();
            }
        }
        // Does f clash with anything queued or posted and not finished?
        bool conflictsAny(const Footprint &f)
        {
            if (!ringOps())
                return commandConflicts(f);
            for (int pass = 0; pass < 2; ++pass)
            {
                bool hit = footConflicts(f, m_q);
                for (size_t i = 0; !hit && i < m_epochs.size(); ++i)
                    hit = footConflicts(f, m_epochs[i].f);
                if (!hit)
                    return false;
                if (pass == 0)
                    refreshDone();
            }
            return true;
        }

        void postRun()
        {
            if (m_run.empty())
                return;
            const uint64_t index = m_posted.load(std::memory_order_relaxed);
            if (index >= kRingSize)
            {
                const auto t0 = std::chrono::steady_clock::now();
                waitSlot(index); // the slot's previous run is finished
                m_stats.ringSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            PostedRun &slot = m_ring[index % kRingSize];
            slot.draws.swap(m_run);
            slot.cluts.swap(m_runCluts);
            slot.stripUnion = m_runStripUnion;
            slot.op = RingOp::None;
            m_run.clear();
            m_runCluts.clear();
            m_runStripUnion = 0;
            const uint32_t need = wakeFew() ? needOf(slot) : 0u;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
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
            clearQueued();
            m_epochs.clear();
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
            slot.op = RingOp::None;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();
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
            bool wide = false; // claude-swring: pastWidth()
            bool valid = false;
            bool tme = false;
            bool ownKnown = false;
            bool own = false;
            GSContext ctx{};
            Footprint f;
        };
        FootCache m_foot{};
        const GSPrimitiveBatch *m_footFor = nullptr; // claude-lean: the draw m_foot was last compared with, within one command
        bool m_footOnce = false;
        FootCache &footEntry(const GSPrimitiveBatch &b)
        {
            if (m_footFor == &b) // claude-lean: asked before for this command
                return m_foot;
            const bool tme = b.state.prim.tme;
            const bool wide = pastWidth(b); // claude-swring
            if (!footCacheEnabled() || !m_foot.valid || m_foot.tme != tme || m_foot.wide != wide ||
                std::memcmp(&m_foot.ctx, &b.state.context, sizeof(GSContext)) != 0)
            {
                m_foot.valid = true;
                m_foot.tme = tme;
                m_foot.wide = wide;
                std::memcpy(&m_foot.ctx, &b.state.context, sizeof(GSContext));
                m_foot.f = {};
                drawFootprint(b, m_foot.f);
                m_foot.ownKnown = false;
            }
            m_footFor = m_footOnce ? &b : nullptr;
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
        // claude-shardsplit (see patch_shard.py)
        static bool shardSplitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SHARD_SPLIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-shard] draws reading their own target %s\n",
                             enabled ? "use the helpers when the texels they reach miss the pages they write"
                                     : "always on the GS thread (PS2X_GS_SHARD_SPLIT=0)");
                return enabled;
            }();
            return on;
        }
        // One texture axis: [lo, hi] texels before wrapping -> texels read, or false.
        static bool shardWrapAxis(int lo, int hi, int size, uint32_t mode, int rmin, int rmax, int &o0, int &o1)
        {
            switch (mode)
            {
            case 0u: // repeat
                if (lo < 0 || hi >= size)
                    return false;
                o0 = lo; o1 = hi;
                return true;
            case 1u: // clamp
                o0 = std::clamp(lo, 0, size - 1); o1 = std::clamp(hi, 0, size - 1);
                return true;
            case 2u: // region clamp
                if (rmin > rmax)
                    return false;
                o0 = std::clamp(lo, rmin, rmax); o1 = std::clamp(hi, rmin, rmax);
                return true;
            default:
                return false;
            }
        }
        // claude-ownsplit
        static bool ownSplitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_OWN_SPLIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ownsplit] sprites beside or exactly on their own texture %s\n",
                             enabled ? "use the helpers" : "as before (PS2X_GS_OWN_SPLIT=0)");
                return enabled;
            }();
            return on;
        }
        struct SpriteTexels
        {
            int u0 = INT_MAX, u1 = -1, v0 = INT_MAX, v1 = -1; // texels taken with any weight
            bool own = true;                                  // pixel (x, y) takes texel (x, y) alone
        };
        // The texels an fst sprite takes: the sums of fastras::drawSpriteFast (tapOf) for every column and row. False = not known.
        static bool spriteTexels(const GSPrimitiveBatch &b, SpriteTexels &r)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            if (b.vertexCount < 2u || st.prim.type != GS_PRIM_SPRITE || !st.prim.fst || !st.prim.tme)
                return false;
            const GSVertex &a = b.vertices[0], &c = b.vertices[1];
            const int ofx = ctx.xyoffset.ofx >> 4, ofy = ctx.xyoffset.ofy >> 4;
            int x0 = static_cast<int>(a.x) - ofx, y0 = static_cast<int>(a.y) - ofy;
            int x1 = static_cast<int>(c.x) - ofx, y1 = static_cast<int>(c.y) - ofy;
            if (x0 > x1)
                std::swap(x0, x1);
            if (y0 > y1)
                std::swap(y0, y1);
            const int spanX = std::max(1, x1 - x0), spanY = std::max(1, y1 - y0);
            const int ux1 = x0 + spanX - 1, uy1 = y0 + spanY - 1;
            const int sx0 = ctx.scissor.x0, sx1 = ctx.scissor.x1, sy0 = ctx.scissor.y0, sy1 = ctx.scissor.y1;
            if (ux1 < sx0 || x0 > sx1 || uy1 < sy0 || y0 > sy1 || sx0 < 0 || sy0 < 0 || sx1 > 4095 || sy1 > 4095)
                return false;
            const bool linear = st.linearFilter;
            const uint64_t clamp = ctx.clamp;
            const auto axis = [linear, &r](int first, int last, int from, int span, int t0, int t1, int size, uint32_t mode,
                                           int rmin, int rmax, int &lo, int &hi) -> bool
            {
                const float a0 = static_cast<float>(t0), a1 = static_cast<float>(t1), spanF = static_cast<float>(span);
                const auto take = [&](int i) -> int
                {
                    int o0, o1;
                    if (!shardWrapAxis(i, i, size, mode, rmin, rmax, o0, o1))
                        return -1;
                    lo = std::min(lo, o0);
                    hi = std::max(hi, o0);
                    return o0;
                };
                for (int p = first; p <= last; ++p)
                {
                    const float t = (static_cast<float>(p - from) + 0.5f) / spanF;
                    const float texF = a0 + (a1 - a0) * t;
                    const int fixed = static_cast<int>((texF * 16.0f) + 0.5f);
                    const float texS = static_cast<float>(static_cast<uint16_t>(std::clamp(fixed, 0, 0xFFFF))) / 16.0f;
                    const float sf = texS - 0.5f;
                    const int i0 = linear ? static_cast<int>(std::floor(sf)) : static_cast<int>(texS);
                    const int at = take(i0);
                    if (at < 0)
                        return false;
                    const bool second = linear && sf != static_cast<float>(i0); // a second texel of weight 0 does not count
                    if (second && take(i0 + 1) < 0)
                        return false;
                    r.own = r.own && at == p && !second;
                }
                return true;
            };
            return axis(std::clamp(x0, sx0, sx1), std::clamp(ux1, sx0, sx1), x0, spanX, a.u >> 4, c.u >> 4, st.textureWidth,
                        static_cast<uint32_t>(clamp & 3u), static_cast<int>((clamp >> 4) & 0x3FFu), static_cast<int>((clamp >> 14) & 0x3FFu), r.u0, r.u1) &&
                   axis(std::clamp(y0, sy0, sy1), std::clamp(uy1, sy0, sy1), y0, spanY, a.v >> 4, c.v >> 4, st.textureHeight,
                        static_cast<uint32_t>((clamp >> 2) & 3u), static_cast<int>((clamp >> 24) & 0x3FFu), static_cast<int>((clamp >> 34) & 0x3FFu), r.v0, r.v1);
        }
        // A sprite on its own texture, every pixel reading only itself: rows stay apart, so the strips may draw it. A pixel's
        // row is also the strip of every earlier draw to it in this frame buffer, so it needs no wait for them either.
        static bool ownPixelsOnly(const GSPrimitiveBatch &b)
        {
            if (!ownSplitOn())
                return false;
            const auto &ctx = b.state.context;
            const auto &tex = ctx.tex0;
            if ((tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || (ctx.frame.psm != GS_PSM_CT32 && ctx.frame.psm != GS_PSM_CT24) ||
                (ctx.zbuf.psm != GS_PSM_Z32 && ctx.zbuf.psm != GS_PSM_Z24) || ((ctx.tex1 >> 2) & 7u) != 0u || !fastSprites())
                return false;
            if (tex.tbp0 != static_cast<uint32_t>(ctx.frame.fbp) * 32u || tex.tbw != std::max<uint32_t>(ctx.frame.fbw, 1u))
                return false;
            // Depth must not be written, so that it cannot land on the texels.
            if (!ctx.zbuf.zmask && !((ctx.test & 1u) != 0u && ((ctx.test >> 1) & 7u) == 0u && ((ctx.test >> 12) & 3u) != 2u))
                return false;
            SpriteTexels r;
            return spriteTexels(b, r) && r.own;
        }
        static bool fastSprites() // the drawing code that reads texels straight from memory (fastras::enabled())
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FASTRAST");
                return !(v && v[0] == '0');
            }();
            return on;
        }
        // Pages the texels of this draw can come from (32/24/16-bit textures), or false.
        static bool shardTexturePages(const GSPrimitiveBatch &b, PageMask &out)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            const auto &tex = ctx.tex0;
            if (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24 && tex.psm != GS_PSM_CT16 && tex.psm != GS_PSM_CT16S)
                return false;
            if (((ctx.tex1 >> 2) & 7u) != 0u)
                return false; // mipmapped
            const uint32_t n = std::min<uint32_t>(b.vertexCount, 3u);
            if (n == 0u)
                return false;
            const int tw = std::max<int>(st.textureWidth, 1), th = std::max<int>(st.textureHeight, 1);
            float u0 = 0, u1 = 0, v0 = 0, v1 = 0;
            for (uint32_t i = 0; i < n; ++i)
            {
                const GSVertex &v = b.vertices[i];
                float u, t;
                if (st.prim.fst)
                {
                    u = static_cast<float>(v.u) / 16.0f;
                    t = static_cast<float>(v.v) / 16.0f;
                }
                else
                {
                    if (!(v.q > 0.0f) || !std::isfinite(v.q))
                        return false;
                    u = v.s / v.q * static_cast<float>(tw);
                    t = v.t / v.q * static_cast<float>(th);
                }
                if (!std::isfinite(u) || !std::isfinite(t) || std::fabs(u) > 1e6f || std::fabs(t) > 1e6f)
                    return false;
                if (i == 0u) { u0 = u1 = u; v0 = v1 = t; }
                else { u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, t); v1 = std::max(v1, t); }
            }
            const uint64_t clamp = ctx.clamp;
            int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            SpriteTexels exact;
            if (ownSplitOn() && spriteTexels(b, exact))
            {
                x0 = exact.u0; x1 = exact.u1; y0 = exact.v0; y1 = exact.v1;
            }
            else if (!shardWrapAxis(static_cast<int>(std::floor(u0)) - 2, static_cast<int>(std::ceil(u1)) + 2, tw,
                               static_cast<uint32_t>(clamp & 3u), static_cast<int>((clamp >> 4) & 0x3FFu),
                               static_cast<int>((clamp >> 14) & 0x3FFu), x0, x1) ||
                !shardWrapAxis(static_cast<int>(std::floor(v0)) - 2, static_cast<int>(std::ceil(v1)) + 2, th,
                               static_cast<uint32_t>((clamp >> 2) & 3u), static_cast<int>((clamp >> 24) & 0x3FFu),
                               static_cast<int>((clamp >> 34) & 0x3FFu), y0, y1))
                return false;
            if (x0 < 0 || y0 < 0 || x1 < x0 || y1 < y0)
                return false;
            uint32_t pw = 64u, ph = 32u;
            pageSize(tex.psm, pw, ph);
            const uint32_t pagesWide = (std::max<uint32_t>(tex.tbw, 1u) * 64u) / pw;
            const uint32_t base = static_cast<uint32_t>(tex.tbp0) >> 5;
            const uint32_t spill = (tex.tbp0 & 31u) != 0u ? 1u : 0u;
            const uint32_t cx0 = static_cast<uint32_t>(x0) / pw, cx1 = static_cast<uint32_t>(x1) / pw;
            for (uint32_t py = static_cast<uint32_t>(y0) / ph; py <= static_cast<uint32_t>(y1) / ph; ++py)
                markPages(out, base + py * pagesWide + cx0, cx1 - cx0 + 1u + spill);
            return true;
        }
        // A draw that looked like it samples its own target: its footprint with the texture pages it
        // can really read, if those miss the pages it writes.
        bool shardFootprint(const GSPrimitiveBatch &b, Footprint &f)
        {
            if (!shardSplitOn())
                return false;
            const Footprint &whole = footprintOf(b);
            f = {};
            f.w = whole.w;
            f.w32 = whole.w32;
            if (!shardTexturePages(b, f.rFull))
                return false;
            return !overlaps(f.rFull, f.w);
        }

        // claude-swboss
        static bool alignSetting()
        {
            const char *v = std::getenv("PS2X_GS_ALIGN");
            const bool enabled = ringOps() && fastSprites() && (reachOn() & 2) != 0 && !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-row] full-screen copies %s\n", enabled ? "follow the drawing row by row" : "wait for all drawing (PS2X_GS_ALIGN=0)");
            return enabled;
        }
        static bool alignOn()
        {
            static const bool on = alignSetting();
            return on;
        }
        // Every row of this sprite takes its texels from the same row of a buffer as wide as the frame buffer.
        static bool rowsFollow(const GSPrimitiveBatch &b, bool wide)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            const auto &tex = ctx.tex0;
            if (wide || st.prim.type != GS_PRIM_SPRITE || !st.prim.tme || !st.prim.fst || b.vertexCount < 2u ||
                (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || (tex.tbp0 & 31u) != 0u || tex.tbw != ctx.frame.fbw || tex.tbw == 0u || st.textureWidth > static_cast<int>(tex.tbw) * 64 || textureLastCol(tex, ctx.clamp) >= tex.tbw * 64u ||
                (ctx.frame.psm != GS_PSM_CT32 && ctx.frame.psm != GS_PSM_CT24) || (ctx.zbuf.psm != GS_PSM_Z32 && ctx.zbuf.psm != GS_PSM_Z24) ||
                ((ctx.tex1 >> 2) & 7u) != 0u || ((ctx.clamp >> 2) & 3u) > 1u)
                return false;
            const GSVertex &p = b.vertices[0], &q = b.vertices[1];
            const int ofy = ctx.xyoffset.ofy >> 4;
            int y0 = static_cast<int>(p.y) - ofy, y1 = static_cast<int>(q.y) - ofy;
            return y1 > y0 && static_cast<int>(p.v >> 4) == y0 && static_cast<int>(q.v >> 4) == y1 && y1 <= st.textureHeight && y1 <= 4094;
        }
        // What such a sprite really touches: the texture is often declared larger than the picture in it, up to the pages of the depth
        // buffer, and depth is neither read nor written. False, and f as it was, when it draws on its own texture.
        static bool followFootprint(const GSPrimitiveBatch &b, Footprint &f)
        {
            const auto &ctx = b.state.context;
            Footprint p;
            const uint32_t last = lastRow(b);
            markPages(p.w, ctx.frame.fbp, targetPageCount(ctx.frame.psm, b, last));
            if (ctx.frame.psm == GS_PSM_CT32)
                markPages(p.w32, ctx.frame.fbp, targetPageCount(ctx.frame.psm, b, last));
            if ((ctx.test & (1ull << 16)) != 0u)
            {
                markPages(p.w, ctx.zbuf.zbp, targetPageCount(ctx.zbuf.psm, b, last));
                markPages(p.w32, ctx.zbuf.zbp, targetPageCount(ctx.zbuf.psm, b, last));
            }
            const int y1 = std::min<int>(static_cast<int>(b.vertices[1].y) - (ctx.xyoffset.ofy >> 4) - 1, ctx.scissor.y1);
            if (y1 < 0)
                return false;
            markPages(p.rFull, ctx.tex0.tbp0 >> 5, bufferPageCount(ctx.tex0.psm, ctx.tex0.tbw, static_cast<uint32_t>(y1)));
            if (overlaps(p.rFull, p.w))
                return false;
            f = p;
            return true;
        }
        struct QueuedWriter // the queued draws into one pair of buffers
        {
            uint64_t frame, zbuf;
            uint32_t last; // lowest row they can reach
            bool wide;     // one of them reaches past the buffer's width, where memory is another row's
            PageMask w;
        };
        struct QueuedReader // queued draws that follow the rows of the buffer at page 'base'
        {
            uint32_t base, width;
            PageMask r;
        };
        std::vector<QueuedWriter> m_qWriters;
        std::vector<QueuedReader> m_qReaders;
        PageMask m_qLoose{}; // pages read in full by all other queued draws
        // Pages r of a buffer at 'base', 'width' pages wide, are written by these draws as rows of that same buffer only.
        static bool sameRows(uint32_t base, uint32_t width, const PageMask &r, uint64_t frame, uint64_t zbuf, uint32_t last)
        {
            if ((frame >> 24) != base || ((frame >> 8) & 0xFFFFu) != width || ((frame & 0xFFu) != GS_PSM_CT32 && (frame & 0xFFu) != GS_PSM_CT24))
                return false;
            PageMask z{};
            markPages(z, static_cast<uint32_t>(zbuf >> 8), bufferPageCount(static_cast<uint32_t>(zbuf & 0xFFu), width, last));
            return !overlaps(z, r);
        }
        static uint32_t lastRow(const GSPrimitiveBatch &b)
        {
            return static_cast<uint32_t>(std::max<int>(b.state.context.scissor.y1, 0));
        }
        void clearQueued()
        {
            m_q = {};
            m_qHasKey = false;
            m_qWriters.clear();
            m_qReaders.clear();
            m_qLoose = {};
        }
        bool drawWaits(const Footprint &f, uint64_t fk, uint64_t zk, bool follows, bool wide, const GSPrimitiveBatch &b) const
        {
            if (overlaps(f.rHigh, m_q.w32) || overlaps(f.w, m_qLoose) || overlaps(f.w32, m_q.rHigh) || (!follows && overlaps(f.rFull, m_q.w)))
                return true;
            for (const QueuedWriter &k : m_qWriters)
                if ((k.frame != fk || k.zbuf != zk || k.wide || wide) && overlaps(f.w, k.w))
                    return true;
            for (const QueuedReader &k : m_qReaders)
                if (overlaps(f.w, k.r) && (wide || !sameRows(k.base, k.width, k.r, fk, zk, lastRow(b))))
                    return true;
            if (follows)
                for (const QueuedWriter &k : m_qWriters)
                    if (overlaps(f.rFull, k.w) && (k.wide || !sameRows(b.state.context.tex0.tbp0 >> 5, b.state.context.tex0.tbw, f.rFull, k.frame, k.zbuf, k.last)))
                        return true;
            return false;
        }
        void noteDraw(const Footprint &f, uint64_t fk, uint64_t zk, bool follows, bool wide, const GSPrimitiveBatch &b)
        {
            if (m_qWriters.empty() || m_qWriters.back().frame != fk || m_qWriters.back().zbuf != zk)
            {
                size_t i = 0;
                while (i < m_qWriters.size() && (m_qWriters[i].frame != fk || m_qWriters[i].zbuf != zk))
                    ++i;
                if (i == m_qWriters.size())
                    m_qWriters.push_back({fk, zk, 0u, false, {}});
                std::swap(m_qWriters[i], m_qWriters.back());
            }
            orInto(m_qWriters.back().w, f.w);
            m_qWriters.back().wide |= wide;
            m_qWriters.back().last = std::max(m_qWriters.back().last, lastRow(b));
            if (!follows)
            {
                orInto(m_qLoose, f.rFull);
                return;
            }
            const uint32_t base = b.state.context.tex0.tbp0 >> 5, width = b.state.context.tex0.tbw;
            for (QueuedReader &k : m_qReaders)
                if (k.base == base && k.width == width)
                {
                    orInto(k.r, f.rFull);
                    return;
                }
            m_qReaders.push_back({base, width, f.rFull});
        }

        void queueDraw(const GSPrimitiveBatch &b, const Footprint *exact = nullptr)
        {
            Footprint f = exact ? *exact : footprintOf(b);
            const uint64_t fk = frameKeyOf(b), zk = zbufKeyOf(b);
            bool follows = false;
            const bool wide = exact ? pastWidth(b) : footEntry(b).wide;
            if (alignOn())
                follows = rowsFollow(b, wide) && followFootprint(b, f);
            if (ringOps())
            {
                if (alignOn() ? drawWaits(f, fk, zk, follows, wide, b) : crossesQueued(f) || (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w)))
                    postOp(RingOp::Barrier, Footprint{}, [](PostedRun &) {});
                if (alignOn())
                    noteDraw(f, fk, zk, follows, wide, b);
            }
            else if (crossesQueued(f))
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
            // claude-swring: the pages exactly as the upload goes through them, also past the buffer's width, and for T8 and T4
            // with an odd width, whose rows are only (DBW*64)/128 pages apart.
            if ((reachOn() & 1) != 0 && (x1 >= widthPx || widthPx % pw != 0u))
                for (uint32_t py = y0 / ph; py <= y1 / ph; ++py)
                    mark(basePage + py * (widthPx / pw) + x0 / pw, x1 / pw - x0 / pw + 1u + spill);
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

        // claude-clutring
        static bool clutSkipOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_SKIP");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-clut] palette loads that read nothing %s\n",
                             enabled ? "run without waiting for queued drawing" : "wait as before (PS2X_GS_CLUT_SKIP=0)");
                return enabled;
            }();
            return on;
        }
        // The palette entries GSCpuBackend::LoadClutUnlocked writes for this TEX0 (none if it reads nothing).
        static void clutEntries(const GSTex0Reg &t, std::vector<uint16_t> &out)
        {
            out.clear();
            const bool fourBit = t.psm == GS_PSM_T4 || t.psm == GS_PSM_T4HL || t.psm == GS_PSM_T4HH;
            const bool sixteen = t.cpsm == GS_PSM_CT16 || t.cpsm == GS_PSM_CT16S;
            const bool thirtyTwo = t.cpsm == GS_PSM_CT32 || t.cpsm == GS_PSM_CT24;
            if (!sixteen && !thirtyTwo)
                return;
            const uint32_t entryCount = fourBit ? 16u : 256u;
            const uint32_t destinationBase = (static_cast<uint32_t>(t.csa) & (sixteen ? 0x1Fu : 0x0Fu)) << 4u;
            const bool suffix = t.csm == 0u && thirtyTwo && !fourBit;
            for (uint32_t entry = suffix ? destinationBase : 0u; entry < entryCount; ++entry)
            {
                const uint32_t d = (suffix ? entry : destinationBase + entry) & (sixteen ? 0x1FFu : 0x0FFu);
                out.push_back(static_cast<uint16_t>(d));
                if (!sixteen)
                    out.push_back(static_cast<uint16_t>(d + 256u));
            }
        }
        // Fills read[] with the palette entries queued uploads hold: each from the newest upload of the palette
        // that has it (indices to fromUp). False = wait as before (also when some entries are only in memory).
        bool clutForward(const Command &c, const Footprint &f, std::array<uint16_t, 512> &read,
                         std::vector<uint16_t> &fromUp, bool &partial)
        {
            fromUp.clear();
            partial = false;
            if (!clutForwardOn())
                return false;
            if (c.tex0.csm != 0u) { ++m_fwdWhy[1]; return false; }
            if (footConflicts(f, m_q)) { ++m_fwdWhy[5]; return false; }
            const uint32_t cpsm = c.tex0.cpsm;
            const bool sixteen = cpsm == GS_PSM_CT16 || cpsm == GS_PSM_CT16S;
            if (!(sixteen || cpsm == GS_PSM_CT32)) { ++m_fwdWhy[4]; return false; }
            const bool fourBit = c.tex0.psm == GS_PSM_T4 || c.tex0.psm == GS_PSM_T4HL || c.tex0.psm == GS_PSM_T4HH;
            const uint32_t entryCount = fourBit ? 16u : 256u;
            const uint32_t destinationBase = (static_cast<uint32_t>(c.tex0.csa) & (sixteen ? 0x1Fu : 0x0Fu)) << 4u;
            const bool suffix = !sixteen && !fourBit;
            const uint32_t first = suffix ? destinationBase : 0u, bpp = sixteen ? 2u : 4u;
            std::array<bool, 256> have{};
            uint32_t left = entryCount - first, fromUploads = 0;
            const uint64_t done = doneRuns();
            for (size_t i = m_epochs.size(); left && i-- > 0;)
            {
                const Epoch &e = m_epochs[i];
                if (!footConflicts(f, e.f))
                    continue;
                if (e.end <= done)
                    break; // this and all before it are in memory
                const PostedRun &r = m_ring[(e.end - 1u) % kRingSize];
                const GSTransferCommand &x = r.transfer;
                if (r.op == RingOp::Upload && uploadMissesClut(x, c.tex0))
                    ++m_fwdSkip; // another palette in the same page
                else if (r.op == RingOp::Upload && r.cmd && r.xferFirst && x.bitbltbuf.dpsm == cpsm && x.bitbltbuf.dbp == c.tex0.cbp &&
                         x.trxpos.dsax == 0u && x.trxpos.dsay == 0u && x.trxpos.dir == 0u && x.direction == 0u &&
                         x.trxreg.rrw != 0u && x.trxreg.rrh != 0u)
                {
                    const uint32_t w = x.trxreg.rrw, h = x.trxreg.rrh;
                    const std::vector<uint8_t> &d = r.cmd->data;
                    for (uint32_t entry = first; entry < entryCount; ++entry)
                    {
                        const uint32_t k = entry - first;
                        if (have[k])
                            continue;
                        const uint32_t si = (entry & ~0x18u) | ((entry & 0x08u) << 1u) | ((entry & 0x10u) >> 1u);
                        const uint32_t px = si & 0x0Fu, py = si >> 4u;
                        if (px >= w || py >= h)
                            continue; // not in this upload
                        if ((size_t(py) * w + px + 1u) * bpp > d.size()) { ++m_fwdWhy[8]; return false; } // in a later piece
                        const uint8_t *q = d.data() + (size_t(py) * w + px) * bpp;
                        const uint32_t dst = (suffix ? entry : destinationBase + entry) & (sixteen ? 0x1FFu : 0x0FFu);
                        read[dst] = static_cast<uint16_t>(q[0] | (q[1] << 8));
                        fromUp.push_back(static_cast<uint16_t>(dst));
                        if (!sixteen)
                        {
                            read[dst + 256u] = static_cast<uint16_t>(q[2] | (q[3] << 8));
                            fromUp.push_back(static_cast<uint16_t>(dst + 256u));
                        }
                        have[k] = true;
                        --left;
                    }
                    if (fromUploads == 0u)
                        m_fwdEnd = e.end; // claude-lean
                    ++fromUploads;
                }
                else
                {
                    ++m_fwdWhy[r.op == RingOp::Upload ? 3 : 0];
                    if (m_fwdShown < 12u && r.op == RingOp::Upload)
                    {
                        ++m_fwdShown;
                        std::fprintf(stderr, "[gs-clut] no forward: cbp=%u cpsm=%u psm=%u csa=%u | upload dbp=%u dbw=%u dpsm=%u pos=%u,%u size=%ux%u dir=%u\n",
                                     unsigned(c.tex0.cbp), cpsm, unsigned(c.tex0.psm), unsigned(c.tex0.csa), unsigned(x.bitbltbuf.dbp), unsigned(x.bitbltbuf.dbw),
                                     unsigned(x.bitbltbuf.dpsm), unsigned(x.trxpos.dsax), unsigned(x.trxpos.dsay), unsigned(x.trxreg.rrw), unsigned(x.trxreg.rrh), unsigned(x.trxpos.dir));
                    }
                    return false;
                }
                // Draws of this batch come before its upload: they may have written the entries still to find.
                if (left && footConflicts(f, e.q)) { ++m_fwdWhy[7]; return false; }
            }
            if (!fromUploads) { ++m_fwdWhy[6]; return false; }
            // Entries no queued upload holds would come from memory; check mode found such palettes differ (the
            // backend reads memory through its page cache), so those still wait.
            if (left != 0u) { ++m_fwdPartial; return false; }
            return true;
        }
        // True if the upload x writes none of the blocks a palette at tex0.cbp is read from (cbp .. cbp+3 at most).
        static bool uploadMissesClut(const GSTransferCommand &x, const GSTex0Reg &tex0)
        {
            const uint32_t dp = x.bitbltbuf.dpsm;
            if (!(dp == GS_PSM_CT32 || dp == GS_PSM_CT24 || dp == GS_PSM_CT16 || dp == GS_PSM_CT16S) || x.direction != 0u ||
                x.trxpos.dsax != 0u || x.trxpos.dsay != 0u || x.trxpos.dir != 0u || x.trxreg.rrw > 16u || x.trxreg.rrh > 16u)
                return false;
            // Up to 16x16 from the start: CT32/CT24 blocks dbp+0..3, CT16 dbp+0..1, all in dbp's page.
            const uint32_t ub = x.bitbltbuf.dbp, cb = tex0.cbp;
            return ub > cb + 3u || ub + 3u < cb;
        }
        static bool clutCheckOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_CHECK");
                const bool enabled = v && v[0] == '1';
                if (enabled)
                    std::fprintf(stderr, "[gs-clut] check mode: palettes taken from uploads are also loaded the old way and compared\n");
                return enabled;
            }();
            return on;
        }
        static bool clutForwardOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CLUT_FORWARD");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-clut] a palette just uploaded %s\n",
                             enabled ? "is taken from the upload's data" : "waits for queued drawing (PS2X_GS_CLUT_FORWARD=0)");
                return enabled;
            }();
            return on;
        }
        // GSCpuBackend::LoadClut's CBP register updates, without the load.
        void clutMirror(const GSTex0Reg &t)
        {
            if (!clutLoads(t))
                return;
            if (t.cld == 2u || t.cld == 4u)
                m_feCbp[0] = static_cast<uint32_t>(t.cbp);
            else if (t.cld == 3u || t.cld == 5u)
                m_feCbp[1] = static_cast<uint32_t>(t.cbp);
        }
        // True if GSCpuBackend::LoadClut would read no memory with this TEX0 now.
        bool clutReadsNothing(const GSTex0Reg &t) const
        {
            if (!clutLoads(t))
                return true;
            if (t.cld == 4u && m_feCbp[0] == static_cast<uint32_t>(t.cbp))
                return true;
            if (t.cld == 5u && m_feCbp[1] == static_cast<uint32_t>(t.cbp))
                return true;
            const bool sixteen = t.cpsm == GS_PSM_CT16 || t.cpsm == GS_PSM_CT16S;
            const bool thirtyTwo = t.cpsm == GS_PSM_CT32 || t.cpsm == GS_PSM_CT24;
            return !sixteen && !thirtyTwo;
        }
        // claude-gsupload: could GSCpuBackend::LoadClut load anything with this TEX0?
        static bool clutLoads(const GSTex0Reg &t)
        {
            const bool indexed = t.psm == GS_PSM_T8 || t.psm == GS_PSM_T4 || t.psm == GS_PSM_T8H ||
                                 t.psm == GS_PSM_T4HL || t.psm == GS_PSM_T4HH;
            return indexed && t.cld >= 1u && t.cld <= 5u;
        }
        Footprint clutFootprint(const Command &c) const
        {
            Footprint f;
            uint32_t count = 2u;
            if (c.tex0.csm != 0u)
                count = reachPageCount(4, c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cou * 16u + 255u, c.texclut.cov) + 1u;
            markPages(f.rFull, static_cast<uint32_t>(c.tex0.cbp) >> 5, count);
            return f;
        }

        // Runs a command on the GS thread, after a fence if its pages touch queued draws.
        void runCommand(Command &c, const Footprint *f)
        {
            if (!f || conflictsAny(*f))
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
            void reap(std::deque<CommandDeque> &retired, CommandDeque &batch)
            {
                if (!m_thread.joinable())
                {
                    retired.clear();
                    batch.clear();
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    for (CommandDeque &b : retired)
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
                std::vector<CommandDeque> work;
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
            std::vector<CommandDeque> m_garbage;
            bool m_stop = false;
            std::thread m_thread;
        };

        // claude-swboss. All of this is the GS thread's.
        static std::chrono::steady_clock::duration envMs(const char *name, int def)
        {
            const char *v = std::getenv(name);
            return std::chrono::milliseconds(v && *v ? std::max(0, std::atoi(v)) : def);
        }
        // Is this full-screen sprite for the helpers? Both ways work on the same memory and this one goes the way of every other draw, so any may follow the other.
        bool rowsNow()
        {
            const int mode = ps2x_gsRowMode();
            if (mode != 1)
            {
                if (mode == 3)
                {
                    m_rowRandom = m_rowRandom * 1103515245u + 12345u;
                    return ((m_rowRandom >> 20) & 1u) != 0u;
                }
                return mode == 2;
            }
            static const auto late = envMs("PS2X_GS_LATE_MS", 25), hold = envMs("PS2X_GS_LATE_HOLD_MS", 250);
            const auto now = std::chrono::steady_clock::now();
            if (now - m_busyFrom >= late)
                m_lateUntil = now + hold;
            return now < m_lateUntil;
        }
        // A batch of commands was taken; waited: there was none before it. With the helpers done as well, everything had come to rest.
        void noteStart(bool waited)
        {
            if (waited && doneRuns() >= m_posted.load(std::memory_order_relaxed))
                m_busyFrom = std::chrono::steady_clock::now();
        }
        // Every ten seconds or so: where the full-screen sprites went.
        void rowReport(std::chrono::steady_clock::time_point now, bool last)
        {
            if (!last && now - m_rowReported < std::chrono::seconds(10))
                return;
            if (m_rowCount[0] + m_rowCount[1] + m_rowCount[2] != 0u)
                std::fprintf(stderr, "[gs-row] full-screen sprites in %.1f s: %u by the helpers, %u by the graphics chip; %u without effect left out\n",
                             std::chrono::duration<double>(now - m_rowReported).count(), m_rowCount[0], m_rowCount[1], m_rowCount[2]);
            m_rowCount[0] = m_rowCount[1] = m_rowCount[2] = 0u;
            m_rowReported = now;
        }
        uint32_t m_rowCount[3]{}, m_rowRandom = 1u;
        std::chrono::steady_clock::time_point m_busyFrom = std::chrono::steady_clock::now(), m_lateUntil{}, m_rowReported = m_busyFrom;

        void workerLoopAsync()
        {
#ifdef LEAN_AB
            SetThreadDescription(GetCurrentThread(), L"GSWorker"); // so that a tool can count its cycles
#endif
            startAsyncHelpers();
            BatchReaper reaper;
            CommandDeque batch;
            std::vector<SpriteDraw> gpuRun;
            Footprint gpuFootprint;
            gpuRun.reserve(kGpuSpriteBatchLimit);
            const auto flushGpu = [&] {
                if (gpuRun.empty())
                    return;
                if (conflictsAny(gpuFootprint))
                {
                    if (ringOps())
                    {
                        postOp(RingOp::Gpu, gpuFootprint, [&](PostedRun &slot) { slot.sprites.swap(gpuRun); });
                        gpuRun.clear();
                        gpuFootprint = {};
                        return;
                    }
                    fence(kFenceGpu);
                }
                else
                    ++m_stats.overlapped;
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    std::lock_guard<std::mutex> gpuLock(m_gpuMutex);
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
            std::deque<CommandDeque> retired;
            uint64_t retiredCommands = 0;
            // claude-gsupload: per retired batch, its commands and the run count it is finished at.
            struct RetiredInfo
            {
                uint64_t commands, end;
            };
            std::deque<RetiredInfo> retiredInfo;
            // Reports and frees the retired batches whose runs are finished.
            const auto reapDone = [&] {
                uint64_t n = 0;
                const uint64_t done = retiredInfo.empty() ? 0u : doneRuns();
                while (!retiredInfo.empty() && retiredInfo.front().end <= done)
                {
                    n += retiredInfo.front().commands;
                    CommandDeque b = std::move(retired.front());
                    std::deque<CommandDeque> none;
                    reaper.reap(none, b);
                    retired.pop_front();
                    retiredInfo.pop_front();
                }
                if (n == 0u)
                    return;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_completed += n;
                }
                retiredCommands -= n;
                m_doneCv.notify_all();
            };
            bool waited = true;
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    waited = m_queue.empty();
                    m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                    if (m_queue.empty() && m_stop)
                        break;
                    batch.swap(m_queue);
                }
                const auto batchStart = std::chrono::steady_clock::now();
                m_stats.idleSec += std::chrono::duration<double>(batchStart - m_batchEnd).count();
                m_spaceCv.notify_all();
                noteStart(waited);
                rowReport(batchStart, false);
                uint64_t executed = 0;
                // claude-lean
                const bool lean = leanOn();
                m_footOnce = lean;
                if (!lean)
                    m_clutLive = nullptr;
                auto ahead = batch.begin();
                if (lean)
                    for (int i = 0; i < 4 && ahead != batch.end(); ++i)
                        ++ahead;
                else
                    ahead = batch.end();
                for (Command &c : batch)
                {
                    m_footFor = nullptr;
                    if (ahead != batch.end())
                    {
                        const char *p = reinterpret_cast<const char *>(&*ahead);
                        for (size_t i = 0; i < sizeof(Command); i += 64u)
                            _mm_prefetch(p + i, _MM_HINT_T0);
                        ++ahead;
                    }
                    try
                    {
                        if (c.kind == Kind::Submit)
                        {
                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            // claude-swboss
                            const bool isSprite = c.batch.state.prim.type == GS_PRIM_SPRITE;
                            if (isSprite && ps2x_gsSpriteDoesNothing(c.batch))
                            {
                                ++m_rowCount[2];
                                ++executed;
                                continue;
                            }
                            const bool byRows = isSprite && ps2x_gsRowSprite(c.batch) && rowsNow();
                            if (byRows)
                                ++m_rowCount[0];
                            if (auto sprite = byRows ? std::nullopt : prepareGpuSprite(c.batch))
                            {
                                ++m_rowCount[1];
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
                            Footprint shard;
                            if (ownTargetOf(c.batch) && shardFootprint(c.batch, shard))
                            {
                                ++m_stats.ownShard;
                                queueDraw(c.batch, &shard);
                            }
                            else if (ownTargetOf(c.batch) && ownPixelsOnly(c.batch))
                            {
                                const Footprint &whole = footprintOf(c.batch);
                                shard = {};
                                shard.w = whole.w;
                                shard.w32 = whole.w32;
                                ++m_stats.ownShard;
                                queueDraw(c.batch, &shard);
                            }
                            else if (ownTargetOf(c.batch))
                            {
                                static const bool shardDebug = std::getenv("PS2X_GS_SHARDDEBUG") != nullptr;
                                static int shardShown = 0;
                                if (shardDebug && shardShown < 16)
                                {
                                    ++shardShown;
                                    const auto &x = c.batch.state.context;
                                    std::fprintf(stderr, "[gs-shard] serial prim=%d fst=%d n=%u frame fbp=%u fbw=%u psm=%u zbp=%u zpsm=%u tz=%d tex tbp=%u tbw=%u psm=%u tw=%u th=%u clamp=%llx tex1=%llx",
                                                 int(c.batch.state.prim.type), int(c.batch.state.prim.fst), c.batch.vertexCount, x.frame.fbp, x.frame.fbw,
                                                 unsigned(x.frame.psm), x.zbuf.zbp, unsigned(x.zbuf.psm), int(touchesZ(x)), x.tex0.tbp0, unsigned(x.tex0.tbw),
                                                 unsigned(x.tex0.psm), unsigned(x.tex0.tw), unsigned(x.tex0.th), (unsigned long long)x.clamp, (unsigned long long)x.tex1);
                                    for (uint32_t i = 0; i < c.batch.vertexCount && i < 3u; ++i)
                                        std::fprintf(stderr, " v%u=(%.1f,%.1f uv %.1f,%.1f)", i, c.batch.vertices[i].x, c.batch.vertices[i].y,
                                                     c.batch.vertices[i].u / 16.0, c.batch.vertices[i].v / 16.0);
                                    std::fprintf(stderr, "\n");
                                }
                                const Footprint f = footprintOf(c.batch);
                                ++m_stats.serialOwnTarget;
                                if (ownRing())
                                {
                                    postOp(RingOp::Own, f, [&](PostedRun &slot) {
                                        slot.cmd = &c;
                                        slot.begin = m_ownCacheStale;
                                        slot.cluts.resize(1);
                                        m_cpu->CopyClutUnlocked(slot.cluts[0]);
                                    });
                                    m_ownCacheStale = false;
                                }
                                else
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
                                if (ringOps() && !clutLoads(c.tex0))
                                    break;
                                const Footprint f = clutFootprint(c);
                                std::array<uint16_t, 512> read;
                                static thread_local std::vector<uint16_t> fromUp;
                                bool partial = false;
                                // claude-lean
                                const uint64_t key = clutKey(c.tex0);
                                ClutMemo &memo = clutSlot(key);
                                if (lean && memo.key == key && memo.ops == m_ringOpsPosted && !clutCheckOn() && !clutReadsNothing(c.tex0) && !m_epochs.empty() &&
                                    m_epochs.front().end <= memo.end && !footConflicts(f, m_q))
                                {
                                    ++m_stats.clutFwd;
                                    ++m_clutMemoHits;
                                    const uint32_t cbp0 = m_feCbp[0], cbp1 = m_feCbp[1];
                                    clutMirror(c.tex0);
                                    m_ownCacheStale = true;
                                    if (m_clutLive == &memo && m_clutLiveKey == key && m_clutLiveOps == memo.ops && cbp0 == m_feCbp[0] && cbp1 == m_feCbp[1])
                                    {
                                        ++m_clutSame; // in use already, and in the open run
                                        break;
                                    }
                                    std::array<uint16_t, 512> cur;
                                    m_cpu->CopyClutUnlocked(cur);
                                    for (uint16_t i : memo.fromUp)
                                        cur[i] = memo.read[i];
                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                    m_clutLive = &memo;
                                    m_clutLiveKey = key;
                                    m_clutLiveOps = memo.ops;
                                    if (!m_run.empty())
                                        m_runCluts.push_back(cur);
                                    break;
                                }
                                m_clutLive = nullptr;
                                if (clutSkipOn() && clutReadsNothing(c.tex0))
                                {
                                    ++m_stats.clutSkip; // claude-clutring: no memory read, so no wait
                                    execute(c);
                                }
                                else if (clutForwardOn() && conflictsAny(f) && clutForward(c, f, read, fromUp, partial))
                                {
                                    // claude-clutring: entries from the upload that wrote them, no wait
                                    ++m_stats.clutFwd;
                                    std::array<uint16_t, 512> cur;
                                    if (partial)
                                        execute(c); // the entries no queued work writes, from memory now
                                    else
                                        clutMirror(c.tex0);
                                    m_cpu->CopyClutUnlocked(cur);
                                    for (uint16_t i : fromUp)
                                        cur[i] = read[i];
                                    if (clutCheckOn())
                                    {
                                        runCommand(c, &f); // the old way: wait, then load from memory
                                        std::array<uint16_t, 512> old;
                                        m_cpu->CopyClutUnlocked(old);
                                        ++m_clutChecks;
                                        if (old != cur && m_clutBad++ < 10u)
                                            std::fprintf(stderr, "[gs-clut] CHECK: palette at cbp=%u taken from the upload differs from the one loaded\n",
                                                         unsigned(c.tex0.cbp));
                                    }
                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                    if (lean && !partial) // claude-lean
                                    {
                                        memo.key = key;
                                        memo.ops = m_ringOpsPosted;
                                        memo.end = m_fwdEnd;
                                        memo.read = read;
                                        memo.fromUp = fromUp;
                                        m_clutLive = &memo;
                                        m_clutLiveKey = key;
                                        m_clutLiveOps = memo.ops;
                                    }
                                }
                                else
                                    runCommand(c, &f);
                                m_ownCacheStale = true;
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
                                m_ownCacheStale = true;
                                break;
                            case Kind::BeginTransfer:
                                if (c.transfer.direction == 0u)
                                {
                                    m_lastTransfer = c.transfer;
                                    execute(c); // host -> local: no VRAM access yet
                                    m_xferReset.store(false, std::memory_order_relaxed);
                                    m_xfer = Xfer::Fresh;
                                    m_xferSeen = 0u; // claude-clutring
                                }
                                else
                                {
                                    m_xfer = Xfer::Blocked;
                                    runCommand(c, nullptr);
                                }
                                break;
                            case Kind::VsyncMark:
                            {
                                Footprint f;
                                f.rFull.fill(~uint64_t{0});
                                if (!ringOps() || !snapSlots() || !markPresentEnabled())
                                    runCommand(c, nullptr);
                                // Also when an earlier snapshot is still in the ring: they stay in order.
                                else if (conflictsAny(f) || m_snapEnd > doneRuns())
                                {
                                    postOp(RingOp::Snap, f, [&](PostedRun &slot) { slot.cmd = &c; });
                                    m_snapEnd = m_posted.load(std::memory_order_relaxed);
                                }
                                else
                                    runCommand(c, &f);
                                break;
                            }
                            case Kind::UploadImage:
                            {
                                const Footprint f = uploadFootprint();
                                if (m_xferReset.load(std::memory_order_relaxed))
                                    m_xfer = Xfer::Blocked;
                                if (ringOps() && m_xfer != Xfer::Blocked)
                                {
                                    const bool begin = m_xfer == Xfer::Fresh;
                                    if (m_xfer == Xfer::Deferred || (begin && conflictsAny(f)))
                                    {
                                        m_xfer = Xfer::Deferred;
                                        postOp(RingOp::Upload, f, [&](PostedRun &slot) {
                                            slot.cmd = &c;
                                            slot.begin = begin;
                                            slot.transfer = m_lastTransfer;
                                            slot.xferFirst = m_xferSeen == 0u; // claude-clutring: first data of the transfer
                                        });
                                        m_xferSeen += c.data.size(); // claude-clutring
                                        break;
                                    }
                                    m_xfer = Xfer::Immediate;
                                }
                                m_xferSeen += c.data.size(); // claude-clutring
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
                if (ringOps() && deferBatchFence())
                {
                    const uint64_t end = m_posted.load(std::memory_order_relaxed);
                    retired.push_back(std::move(batch));
                    batch = {};
                    retiredInfo.push_back({executed, end});
                    retiredCommands += executed;
                    ++m_stats.deferredBatches;
                    reapDone();
                    const auto t0 = std::chrono::steady_clock::now();
                    if (retired.size() > 16u)
                    {
                        waitDone(retiredInfo.front().end);
                        reapDone();
                    }
                    // Out of commands: wait for the helpers, but go on as soon as more arrive.
                    // claude-swmisc: when stopping with draws left, the fence after the loop waits for them.
                    if (idleWaitOn() && !retired.empty())
                    {
                        for (int spin = idleSpin(); spin > 0 && !allDone(end); --spin)
                        {
                            for (int i = 0; i < 64; ++i)
                                _mm_pause();
                            std::lock_guard<std::mutex> lock(m_mutex);
                            if (!m_queue.empty())
                                break;
                        }
                        sleepDone(end, true);
                        reapDone();
                    }
                    for (int spin = 0; !idleWaitOn() && !retired.empty(); ++spin)
                    {
                        bool queued;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            queued = !m_queue.empty();
                        }
                        if (queued)
                            break;
                        if (spin < 400)
                        {
                            for (int i = 0; i < 64; ++i)
                                _mm_pause();
                            reapDone();
                        }
                        else
                        {
                            waitDone(end);
                            reapDone();
                        }
                    }
                    if (retired.empty())
                    {
                        m_fenced = end;
                        clearQueued();
                        m_epochs.clear();
                    }
                    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    m_stats.fenceSec[kFenceBatchEnd] += dt;
                    ++m_stats.fenceByReason[kFenceBatchEnd];
                    m_batchEnd = std::chrono::steady_clock::now();
                    m_stats.busySec += std::chrono::duration<double>(m_batchEnd - batchStart).count();
                    maybePrintStats();
                    continue;
                }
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
            rowReport(std::chrono::steady_clock::now(), true);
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
            CommandDeque batch;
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
            // claude-steady: flip queue
            uint64_t seq = 0;
            std::chrono::steady_clock::time_point at{};
            bool held = false; // a flip the window thread has not taken yet
            bool whole = true; // claude-show: all of VRAM, not only the displayed buffers
        };
        std::atomic<bool> m_snapWhole{false};
        static constexpr int kSlots = 5; // claude-steady: was 3
        MarkSlot m_slots[kSlots];
        int m_latestSlot = -1;
        uint64_t m_snapSeq = 0, m_prevFb = ~0ull, m_flipDrops = 0;
        uint32_t m_heldCount = 0;
        bool m_lastPresentFlip = false;
        uint64_t m_lastPresentSeq = 0;
        std::chrono::steady_clock::time_point m_lastPresentAt{};

    public:
        static bool flipQueue()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_FLIP_QUEUE");
                const bool r = !(v && v[0] == '0');
                std::fprintf(stderr, r ? "[flipq] flip queue on: every game frame reaches the window (PS2X_FLIP_QUEUE=0 = off)\n"
                                       : "[flipq] flip queue off (PS2X_FLIP_QUEUE=0)\n");
                return r;
            }();
            return on;
        }
        // claude-steady: what the last Present() showed (see patch_flipq.py).
        void presentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops)
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            flip = m_lastPresentFlip;
            at = m_lastPresentAt;
            heldLeft = m_heldCount;
            drops = m_flipDrops;
        }
        // claude-show: the number of the newest VBlank picture (0 = none yet, or no slots).
        uint64_t shownSeq()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_lastPresentSeq;
        }
        uint64_t snapSeq()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_latestSlot >= 0 ? m_snapSeq : 0u;
        }
        void waitSnap(uint64_t after, uint32_t ms)
        {
            std::unique_lock<std::mutex> lock(m_markMutex);
            m_slotCv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return m_snapSeq != after || m_latestSlot < 0; });
        }
        uint32_t heldFlips()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_heldCount;
        }

    private:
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
            bool xferFirst = false; // claude-clutring: Upload: first data of its transfer
            uint32_t stripUnion = 0;
            // claude-gsupload: work done once, by whichever thread brings the last strip here; no
            // strip goes past it before it is done.
            RingOp op = RingOp::None;
            std::atomic<uint32_t> opState{0}; // 0 waiting, 1 being done, 2 done
            const Command *cmd = nullptr;
            bool begin = false;
            GSTransferCommand transfer{};
            std::vector<SpriteDraw> sprites;
        };
        struct Epoch
        {
            uint64_t end; // finished once every strip has passed this many runs
            Footprint f;
            Footprint q; // claude-clutring: of that, the draws before the op alone
        };
        // claude-lean: a queue that keeps its memory (std::deque took a heap block per epoch)
        class EpochQueue
        {
        public:
            bool empty() const { return m_count == 0u; }
            size_t size() const { return m_count; }
            Epoch &operator[](size_t i) { return m_items[(m_first + i) & (m_items.size() - 1u)]; }
            Epoch &front() { return m_items[m_first]; }
            void pop_front()
            {
                m_first = (m_first + 1u) & (m_items.size() - 1u);
                --m_count;
            }
            void clear() { m_first = m_count = 0u; }
            void push_back(const Epoch &e)
            {
                if (m_count == m_items.size())
                {
                    std::vector<Epoch> more(m_items.size() * 2u);
                    for (size_t i = 0; i < m_count; ++i)
                        more[i] = (*this)[i];
                    m_items.swap(more);
                    m_first = 0u;
                }
                m_items[(m_first + m_count++) & (m_items.size() - 1u)] = e;
            }
        private:
            std::vector<Epoch> m_items{128};
            size_t m_first = 0u, m_count = 0u;
        };
        // claude-lean: palettes taken from queued uploads. One is still right while no ring work was posted since (ops), the upload's
        // epoch is still listed (so every write to its pages since would have been posted as ring work) and no queued draw writes there.
        struct ClutMemo
        {
            uint64_t key = ~0ull, ops = 0, end = 0;
            std::array<uint16_t, 512> read;
            std::vector<uint16_t> fromUp;
        };
        std::array<ClutMemo, 16> m_clutMemo;
        const ClutMemo *m_clutLive = nullptr; // the palette in use is exactly this one, loaded last
        uint64_t m_clutLiveKey = 0, m_clutLiveOps = 0;
        uint64_t m_ringOpsPosted = 1, m_fwdEnd = 0, m_clutMemoHits = 0, m_clutSame = 0;
        static uint64_t clutKey(const GSTex0Reg &t)
        {
            return static_cast<uint64_t>(t.cbp) | (static_cast<uint64_t>(t.cpsm) << 16) | (static_cast<uint64_t>(t.csm) << 24) |
                   (static_cast<uint64_t>(t.csa) << 32) | (static_cast<uint64_t>(t.psm) << 40) | (static_cast<uint64_t>(t.cld) << 48);
        }
        ClutMemo &clutSlot(uint64_t key)
        {
            return m_clutMemo[((key * 0x9E3779B97F4A7C15ull) >> 60) & 15u];
        }
        EpochQueue m_epochs;               // posted work before the last ring barrier (GS thread)
        std::atomic<uint64_t> m_wake{0};          // bumped when helpers may have something to do
        uint32_t m_feCbp[2] = {0u, 0u}; // claude-clutring: GSCpuBackend's CLUT CBP registers
        size_t m_xferSeen = 0; // claude-clutring: bytes of the current host-to-local transfer so far
        uint64_t m_fwdWhy[9]{};
        uint64_t m_fwdSkip = 0; // claude-clutring: uploads of another palette in the same page passed over
        uint64_t m_fwdPartial = 0; // claude-clutring: palettes only partly in queued uploads (they wait)  // claude-clutring: why a palette was not taken from an upload
        uint32_t m_fwdShown = 0;
        uint64_t m_clutChecks = 0, m_clutBad = 0;
        GSCpuBackend m_uploadCpu;                 // transfer state of the uploads done in the ring
        std::mutex m_uploadMutex, m_gpuMutex;
        enum class Xfer { Blocked, Fresh, Immediate, Deferred };
        uint64_t m_snapEnd = 0;                   // runs posted up to the last ring snapshot (GS thread)
        Xfer m_xfer = Xfer::Blocked;              // the current host -> local transfer (GS thread)
        std::atomic<bool> m_xferReset{false};
        std::atomic<uint64_t> m_opNs[6]{};        // PARSTATS: time in ring work
        uint64_t m_opCount[6]{};
        GSMem::TexturePageCache m_ownCache;       // claude-gsown: the serial draws' texture page (ring)
        bool m_ownCacheStale = true;              // GS thread: drop it before the next one
        static constexpr uint64_t kRingSize = 64;
        std::array<PostedRun, kRingSize> m_ring;
        std::atomic<uint64_t> m_posted{0};                          // runs posted to the helpers
        std::array<std::atomic<uint64_t>, kStrips> m_stripDone{};   // per strip: runs finished
        std::array<std::atomic<bool>, kStrips> m_stripBusy{};       // per strip: a helper is drawing it
        std::atomic<bool> m_asyncStop{false};
        uint32_t m_runStripUnion = 0;
        std::atomic<bool> m_fenceWaiting{false};
        alignas(64) std::atomic<uint64_t> m_doneWant{~uint64_t{0}}; // claude-swmisc: runs the GS thread sleeps for
        GSMem::TexturePageCache m_stealCache; // claude-menusprite: the GS thread's cache for stolen strips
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
        CommandDeque m_queue;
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

// claude-steady: flip queue state for the window thread (see patch_flipq.py).
bool ps2x_gsPresentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops)
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    if (!backend || !GSThreadedBackend::flipQueue())
        return false;
    backend->presentInfo(flip, at, heldLeft, drops);
    return true;
}

uint64_t ps2x_gsSnapSeq()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend ? backend->snapSeq() : 0u;
}

void ps2x_gsWaitSnap(uint64_t after, uint32_t ms)
{
    if (GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire))
        backend->waitSnap(after, ms);
}

uint64_t ps2x_gsShownSeq()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend ? backend->shownSeq() : 0u;
}

uint32_t ps2x_gsHeldFlips()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend && GSThreadedBackend::flipQueue() ? backend->heldFlips() : 0u;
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
    StateLock lock(m_stateMutex);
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
        ps2x_gsLatchDropped(); // claude-swmisc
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
    StateLock lock(m_stateMutex);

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
    StateLock lock(m_stateMutex);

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
    StateLock lock(m_stateMutex);
    m_debugHistoryWrite = 0;
    m_debugHistoryCount = 0;
    m_debugNextSeq = 1;
    m_debugFrameIndex = 0;
    m_debugLastVsyncTick = UINT64_MAX;
}

bool GS::isDebugHistoryPaused() const
{
    StateLock lock(m_stateMutex);
    return m_debugHistoryPaused;
}

void GS::setDebugHistoryPaused(bool paused)
{
    StateLock lock(m_stateMutex);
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool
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
    StateLock lock(m_stateMutex);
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

// claude-swmisc: the latched picture, for the window (written by the window thread; a reset only raises seq).
namespace
{
    struct LatchState
    {
        std::atomic<uint64_t> seq{0}; // goes up with every latched picture that differs from the one before, and when it is thrown away
        uint32_t width = 0, height = 0, displayFbp = 0, sourceFbp = 0;
        bool preferred = false;
    } g_latch;
}
void ps2x_gsLatchDropped() { ++g_latch.seq; }
uint64_t ps2x_gsLatchedPicture(uint32_t &width, uint32_t &height, uint32_t &displayFbp, uint32_t &sourceFbp, bool &preferred)
{
    width = g_latch.width;
    height = g_latch.height;
    displayFbp = g_latch.displayFbp;
    sourceFbp = g_latch.sourceFbp;
    preferred = g_latch.preferred;
    return g_latch.seq.load(std::memory_order_acquire);
}

void GS::latchHostPresentationFrame()
{
    GSPresentationRequest request{};
    // claude-present: the state lock, or (while its holder sleeps in the GS queue) a read of the
    // state it cannot change until it wakes.
    bool locked = !presentNoWait();
    if (locked)
        m_stateMutex.lock();
    else
    {
        g_presenterWaiting.store(true, std::memory_order_seq_cst);
        for (uint32_t spin = 0;; ++spin)
        {
            if (m_stateMutex.try_lock())
            {
                locked = true;
                break;
            }
            const uint64_t g = g_holderAsleep.load(std::memory_order_seq_cst);
            if ((g & 1u) != 0u)
            {
                if (!m_backend || !m_privRegs)
                    continue; // backend being swapped: take the lock
                const GSPresentationRequest r = buildPresentationRequestUnlocked();
                if (g_holderAsleep.load(std::memory_order_seq_cst) == g)
                {
                    request = r;
                    break;
                }
                continue;
            }
            if ((spin & 63u) == 63u)
                std::this_thread::yield();
            else
                _mm_pause();
        }
        g_presenterWaiting.store(false, std::memory_order_seq_cst);
    }
    if (locked)
    {
        ++t_stateDepth;
        struct Unlock
        {
            std::recursive_mutex &m;
            ~Unlock()
            {
                --t_stateDepth;
                m.unlock();
            }
        } unlock{m_stateMutex};
        if (g_pendingPresentEvent.has)
        {
            const PendingPresentEvent e = g_pendingPresentEvent;
            g_pendingPresentEvent.has = false;
            recordPresentDebugEventUnlocked(e.displayFbp, e.sourceFbp, e.width, e.height, e.usedPreferred);
        }
        if (!m_backend || !m_privRegs)
        {
            std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
            m_hostPresentationFrame.clear();
            ++g_latch.seq; // claude-swmisc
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
        // claude-swmisc
        const bool same = g_latch.seq != 0u && hasFrame && m_hasHostPresentationFrame && m_hostPresentationWidth == width && m_hostPresentationHeight == height &&
                          m_hostPresentationFrame.size() == frame.pixels.size() &&
                          std::memcmp(m_hostPresentationFrame.data(), frame.pixels.data(), std::min<size_t>(frame.pixels.size(), size_t{height} * kHostFrameWidth * 4u)) == 0;
        g_latch.seq += same ? 0u : 1u;
        g_latch.width = width;
        g_latch.height = height;
        g_latch.displayFbp = displayFbp;
        g_latch.sourceFbp = sourceFbp;
        g_latch.preferred = usedPreferred;
        m_hostPresentationFrame.swap(frame.pixels); // claude-cmdpool: the old one is used again
        m_hostPresentationWidth = width;
        m_hostPresentationHeight = height;
        m_hostPresentationDisplayFbp = displayFbp;
        m_hostPresentationSourceFbp = sourceFbp;
        m_hostPresentationUsedPreferred = usedPreferred;
        m_hasHostPresentationFrame = hasFrame;
    }
    if (presentSpare().empty())
        presentSpare().swap(frame.pixels); // claude-swmisc
    else
        ps2x_gsGiveFrame(std::move(frame.pixels));

    if (hasFrame)
    {
        // claude-present: recorded now if the state lock is free, else at the next latch.
        if (!presentNoWait())
        {
            StateLock lock(m_stateMutex);
            recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
        }
        else if (m_stateMutex.try_lock())
        {
            ++t_stateDepth;
            recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
            --t_stateDepth;
            m_stateMutex.unlock();
        }
        else
            g_pendingPresentEvent = {true, displayFbp, sourceFbp, width, height, usedPreferred};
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
    StateLock lock(m_stateMutex);
    if (!data || sizeBytes < 16 || !m_backend)
        return;

    if (tryProcessNativeImageUploadPacket(data, sizeBytes))
        return;

    PS2_IF_AGRESSIVE_LOGS({
        const uint32_t packetIndex = logIndex(s_debugGifPacketCount, 48u);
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
    StateLock lock(m_stateMutex);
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
    StateLock lock(m_stateMutex);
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
            const uint32_t debugIndex = logIndex(s_debugGsPackedVertexCount, 64u);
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
            const uint32_t debugIndex = logIndex(s_debugGsPackedVertexCount, 64u);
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
            const uint32_t debugIndex = logIndex(s_debugGsPackedVertexCount, 64u);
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
            const uint32_t debugIndex = logIndex(s_debugGsPackedVertexCount, 64u);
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
    StateLock lock(m_stateMutex);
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
            const uint32_t debugIndex = logIndex(s_debugGsRegisterCount, 128u);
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
            logIndex(s_debugCopyRegCount, 64u) < 64u)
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
            const uint32_t texaIndex = logIndex(s_debugTexaWriteCount, 24u);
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
        const uint32_t debugIndex = logIndex(s_debugGsVertexKickCount, 96u);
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
        GSThreadedBackend *threaded = g_frontLean ? GSThreadedBackend::s_active.load(std::memory_order_relaxed) : nullptr;
        if (threaded && threaded == m_backend.get()) // claude-swgame
        {
            threaded->SubmitBuilt([this, needed] { return buildDrawBatch(needed); },
                                  [this](const GSPrimitiveBatch &batch) { updatePreferredDisplaySourceForDraw(batch); });
        }
        else
        {
            GSPrimitiveBatch batch = buildDrawBatch(needed);
            updatePreferredDisplaySourceForDraw(batch);
            m_backend->Submit(batch);
        }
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
    StateLock lock(m_stateMutex);
    return m_backend && m_backend->ClearFramebuffer(m_ctx[(contextIndex != 0u) ? 1 : 0], rgba);
}

bool GS::clearActiveFramebuffer(uint32_t rgba)
{
    mtvuSyncForGsApi();
    StateLock lock(m_stateMutex);
    return m_backend && m_backend->ClearFramebuffer(activeContext(), rgba);
}

uint32_t GS::consumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    mtvuSyncForGsApi();
    StateLock lock(m_stateMutex);
    return m_backend ? m_backend->ConsumeLocalToHostBytes(dst, maxBytes) : 0u;
}

void GS::setRasterBackend(std::unique_ptr<GSRasterBackend> backend)
{
    mtvuSyncForGsApi();
    if (!backend)
        backend = makeDefaultBackend();

    StateLock lock(m_stateMutex);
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
    StateLock lock(m_stateMutex);
    return m_backend ? m_backend->ReadVram(psm, base, bw, x, y) : 0u;
}

void GS::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    mtvuSyncForGsApi();
    StateLock lock(m_stateMutex);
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
