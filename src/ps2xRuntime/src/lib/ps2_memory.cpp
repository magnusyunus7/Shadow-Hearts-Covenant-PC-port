#include "gpu_game.h"
#include <cmath>
#include <vector>
// claude-gamefast: a second declaration next to the original (patch_gamefast.py).
#define advanceEeTimers advanceEeTimersSlow(uint64_t) noexcept; uint32_t advanceEeTimers
#include "runtime/ps2_memory.h"
#undef advanceEeTimers
#include "runtime/ps2_address.h"
#include "runtime/gs/gs_frontend.h"
#include "ps2_log.h"
#include <atomic>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <algorithm>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>
#include "ThreadNaming.h"
// claude-steady: thread priority without windows.h (raylib names clash with it).
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void *thread, int priority);

// claude-prio: the few threads the whole picture waits for run before the many drawing helpers and other programs.
static void raiseThread()
{
    static const int level = []
    {
        const unsigned hw = std::thread::hardware_concurrency();
        int n = hw < 8u ? 0 : 2; // few cores: the drawing helpers need their turns too
        if (const char *p = std::getenv("PS2X_THREAD_PRIORITY"); p && *p)
            n = std::clamp(std::atoi(p), 0, 2);
        std::fprintf(stderr, "[priority] main threads %+d (%u processor threads)\n", n, hw);
        return n;
    }();
    if (level > 0)
        SetThreadPriority(GetCurrentThread(), level);
}

namespace
{
    // claude-eetimer2
    uint32_t *g_gifStatPtr = nullptr;      // &m_ioRegisters[GIF_STAT] once it exists
    size_t g_gifStatMissSize = ~size_t(0); // map size at the last failed lookup
}

// Diagnostic: raw GIF packet capture (started by the runner's F9 GS snapshot).
// Each record: "GIFP", u32 path (1-3 = PATH1-3, 4 = native packed DMA), u32 size, bytes.
extern uint32_t g_ps2xFrameNo;
extern std::atomic<bool> g_ps2xAutoDumpRequest; // the runner's F9 request

namespace
{
    std::mutex g_gifCaptureMutex;
    FILE *g_gifCaptureFile = nullptr;
    uint32_t g_gifCaptureRemaining = 0;

    // History for PS2X_GSDUMP (claude-capture): the GS VRAM and display registers at each of
    // the last PS2X_GSDUMP_HISTORY display flips (default 90, about 6 s at 15 fps; 2 = the
    // old two-flip history), plus every GIF packet since the oldest. F9 writes the oldest as
    // <file>.pre / <file>.pre.gif (same format as before) and every flip's VRAM as
    // <file>.flips (4 MB each, oldest first) with <file>.flips.txt listing the display
    // registers, so a glitch that is gone before F9 is pressed can still be looked at.
    // claude-eetimer: PS2X_GSDUMP_HISTORY=0 turns the history off even when PS2X_GSDUMP is
    // set (the shared launcher always sets it). The recorder copies every GIF packet, 4 MB of
    // VRAM per flip and drains the GS thread at each flip, all on the VU1 worker: ~13% of the
    // field frame rate. Without it F9 writes no flip history.
    // claude-eetimer: PS2X_GS_QUEUE_FORCE=<n> replaces PS2X_GS_QUEUE (which the shared launcher
    // clears or sets to 512) before the GS frontend first reads it. Runs at program start.
    const bool g_gsQueueForced = [] {
        const char *v = std::getenv("PS2X_GS_QUEUE_FORCE");
        if (!v || !*v)
            return false;
        _putenv_s("PS2X_GS_QUEUE", v);
        std::fprintf(stderr, "[gs-queue] PS2X_GS_QUEUE forced to %s\n", v);
        return true;
    }();
    const bool g_gifHistoryOn = [] {
        const char *h = std::getenv("PS2X_GSDUMP_HISTORY");
        return std::getenv("PS2X_GSDUMP") != nullptr && !(h && h[0] == '0' && h[1] == '\0');
    }();
    struct HistFlip
    {
        std::vector<uint8_t> vram;
        std::vector<uint8_t> packets; // packets after this flip up to the next one
        uint64_t pmode = 0, dispfb1 = 0, display1 = 0, dispfb2 = 0, display2 = 0;
        uint32_t frameNo = 0;
        uint32_t droppedPackets = 0;
    };
    std::deque<HistFlip> g_hist;
    std::vector<uint8_t> g_histCur; // packets since the last flip (or all, before the first)
    uint32_t g_histCurDropped = 0;
    size_t g_histPacketBytes = 0;   // bytes in all g_hist[].packets
    const GSRegisters *g_histRegs = nullptr;

    size_t histDepth()
    {
        static const size_t depth = [] {
            const char *v = std::getenv("PS2X_GSDUMP_HISTORY");
            const long n = v ? std::strtol(v, nullptr, 10) : 90;
            return static_cast<size_t>(std::clamp(n, 2L, 600L));
        }();
        return depth;
    }

    void gifHistoryAppend(uint32_t path, const uint8_t *data, uint32_t sizeBytes)
    {
        std::vector<uint8_t> &pk = g_histCur;
        if (pk.size() + sizeBytes + 12u > 96u * 1024u * 1024u ||
            g_histPacketBytes + pk.size() + sizeBytes + 12u > 1024ull * 1024u * 1024u)
        {
            ++g_histCurDropped;
            return;
        }
        const uint32_t header[3] = {0x50464947u, path, sizeBytes};
        const uint8_t *h = reinterpret_cast<const uint8_t *>(header);
        pk.insert(pk.end(), h, h + sizeof(header));
        pk.insert(pk.end(), data, data + sizeBytes);
    }

    void gifCaptureRecord(uint32_t path, const uint8_t *data, uint32_t sizeBytes)
    {
        std::lock_guard<std::mutex> lock(g_gifCaptureMutex);
        if (g_gifHistoryOn && data)
            gifHistoryAppend(path, data, sizeBytes);
        if (!g_gifCaptureFile || !data)
            return;
        const uint32_t header[3] = {0x50464947u, path, sizeBytes};
        std::fwrite(header, sizeof(header), 1, g_gifCaptureFile);
        std::fwrite(data, 1, sizeBytes, g_gifCaptureFile);
        if (--g_gifCaptureRemaining == 0u)
        {
            std::fclose(g_gifCaptureFile);
            g_gifCaptureFile = nullptr;
        }
    }
}


// Diagnostic (PS2X_FRAMESTATS): VIF1 chain REF payloads that were entirely zero when the
// transfer started. At the next VIF1 kick they are checked again; one that has been filled
// in by then was written by the game after it started the DMA (our DMA reads at once, real
// hardware reads later), so the GS/VU1 got stale data.
struct Ps2xZeroRef
{
    uint32_t addr;
    uint32_t qwc;
    uint32_t frame;
};
static std::vector<Ps2xZeroRef> g_ps2xZeroRefs;
static uint32_t g_ps2xLateFillLogs = 0u;

static bool ps2xAllZero(const uint8_t *p, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; ++i)
        if (p[i] != 0u)
            return false;
    return true;
}

namespace
{
    // The VRAM history step of ps2x_gifHistoryFlip (see below).
    void historyFlipNow(const uint8_t *vram, uint32_t vramBytes)
    {
        if (!g_gifHistoryOn || !vram)
            return;
        std::lock_guard<std::mutex> lock(g_gifCaptureMutex);
        if (!g_hist.empty())
        {
            g_hist.back().packets.swap(g_histCur);
            g_hist.back().droppedPackets = g_histCurDropped;
            g_histPacketBytes += g_hist.back().packets.size();
        }
        g_histCur.clear();
        g_histCurDropped = 0;
        HistFlip f;
        while (g_hist.size() >= histDepth())
        {
            g_histPacketBytes -= g_hist.front().packets.size();
            f.vram.swap(g_hist.front().vram); // reuse the 4 MB buffer
            g_hist.pop_front();
        }
        f.vram.assign(vram, vram + vramBytes);
        if (const GSRegisters *r = g_histRegs)
        {
            f.pmode = r->pmode;
            f.dispfb1 = r->dispfb1;
            f.display1 = r->display1;
            f.dispfb2 = r->dispfb2;
            f.display2 = r->display2;
        }
        f.frameNo = g_ps2xFrameNo;
        g_hist.push_back(std::move(f));
        // Test hook: PS2X_GSDUMP_AT_FLIP=N asks for the F9 dump at the Nth flip (no keypress).
        static const long dumpAt = [] { const char *v = std::getenv("PS2X_GSDUMP_AT_FLIP"); return v ? std::strtol(v, nullptr, 10) : 0L; }();
        static long flips = 0;
        if (dumpAt > 0 && ++flips == dumpAt)
            g_ps2xAutoDumpRequest.store(true, std::memory_order_release);
    }
}

// F9: write <base>.pre (VRAM at the oldest kept flip), <base>.pre.gif (all packets since
// then), and <base>.flips / <base>.flips.txt (VRAM and display registers at every kept flip).
void ps2x_gifHistoryWrite(const std::string &base)
{
    std::lock_guard<std::mutex> lock(g_gifCaptureMutex);
    if (g_hist.empty())
        return;
    if (FILE *f = std::fopen((base + ".pre").c_str(), "wb"))
    {
        std::fwrite(g_hist.front().vram.data(), 1, g_hist.front().vram.size(), f);
        std::fclose(f);
    }
    if (FILE *f = std::fopen((base + ".pre.gif").c_str(), "wb"))
    {
        for (const HistFlip &h : g_hist)
            if (!h.packets.empty())
                std::fwrite(h.packets.data(), 1, h.packets.size(), f);
        if (!g_histCur.empty())
            std::fwrite(g_histCur.data(), 1, g_histCur.size(), f);
        std::fclose(f);
    }
    if (g_hist.size() <= 2u)
        return;
    FILE *v = std::fopen((base + ".flips").c_str(), "wb");
    FILE *t = std::fopen((base + ".flips.txt").c_str(), "w");
    if (t)
        std::fprintf(t, "# index frame pmode dispfb1 display1 dispfb2 display2 packetBytes droppedPackets (VRAM of each flip in .flips, %u bytes each, oldest first; F9 at frame %u)\n",
                     static_cast<unsigned>(g_hist.front().vram.size()), g_ps2xFrameNo);
    size_t i = 0;
    for (const HistFlip &h : g_hist)
    {
        if (v)
            std::fwrite(h.vram.data(), 1, h.vram.size(), v);
        const bool last = i + 1 == g_hist.size();
        if (t)
            std::fprintf(t, "%zu %u %llx %llx %llx %llx %llx %zu %u\n", i, h.frameNo,
                         (unsigned long long)h.pmode, (unsigned long long)h.dispfb1, (unsigned long long)h.display1,
                         (unsigned long long)h.dispfb2, (unsigned long long)h.display2,
                         last ? g_histCur.size() : h.packets.size(), last ? g_histCurDropped : h.droppedPackets);
        ++i;
    }
    if (v)
        std::fclose(v);
    if (t)
        std::fclose(t);
}

void ps2x_gifCaptureStart(const char *path, uint32_t packets)
{
    std::lock_guard<std::mutex> lock(g_gifCaptureMutex);
    if (g_gifCaptureFile || !path || packets == 0u)
        return;
    g_gifCaptureFile = std::fopen(path, "wb");
    g_gifCaptureRemaining = packets;
}

// ---------------------------------------------------------------------------
// Speed: MTVU-style VIF1/VU1/GIF thread (PS2X_MTVU=0 disables).
//
// processVIF1Data (VIF1 unpacks plus every VU1 micro program it starts) and the GIF
// PATH1/2/3 submissions into the GS frontend used about half of the game thread. With
// this enabled, processPendingTransfers() copies the VIF1/GIF data at the moment the DMA
// is kicked (the old code read it at that same moment, synchronously) and hands it to one
// worker thread, which runs exactly the calls the old code made, in the same order. DMA
// completion (CHCR, D_STAT, the DMAC interrupt) is still signalled at the kick, as before.
//
// Everything the worker owns - VU1 memory and state, vif1_regs, the PATH3 mask, the GIF
// arbiter and the GS frontend - is only touched by the EE after the worker has finished
// all work submitted before that access (ps2x_mtvuSync), so what the guest observes is
// unchanged. Sync points: VU1 memory reads/writes, VIF1/GIF register writes, GIF_STAT
// reads, GS privileged register accesses other than display setup and CSR reads, every
// GS frontend entry point used from the EE, and the native GIF chain fast paths.
// VSync marks for the presentation thread are queued behind the work submitted before
// them. PS2X_MTVU_STRICT=1 also syncs on every IO/VU/GS access (bisecting aid).
// PS2X_MTVU_AHEAD (default 2) is how many vblanks the EE may run ahead of the worker.
void ps2x_gsVsyncMarkValues(const uint64_t regs[7]); // GS_FRONTEND.cpp
void ps2x_gsSyncAll();                     // GS_FRONTEND.cpp

namespace ps2x_prof
{
    void registerCurrentThread(const char *name); // HostProfiler.cpp (PS2X_PROFILE)
}

enum Ps2xMtvuReason : int
{
    kMtvuVu1Mem = 0,
    kMtvuVifReg,
    kMtvuGifReg,
    kMtvuGsPrivWrite,
    kMtvuGsPrivRead,
    kMtvuGsApi,
    kMtvuGifFromEe,
    kMtvuStrict,
    kMtvuExternal,
    kMtvuReasonCount
};

namespace
{
    const char *const kMtvuReasonNames[kMtvuReasonCount] = {
        "vu1mem", "vif1reg", "gifreg", "gsprivW", "gsprivR", "gsapi", "gifEE", "strict", "external"};

    enum class MtvuOp : uint8_t
    {
        Gif,          // submitGifPacket(PATH3, data, size, false)
        Vif1,         // processVIF1Data(data, size)
        ArbiterDrain, // m_gifArbiter->drain()
        VsyncMark,    // ps2x_gsVsyncMarkValues(regs)
        HistoryFlip,  // PS2X_GSDUMP history: VRAM as of this point in the stream
        GsWriteReg,   // GS::writeRegister issued by an HLE stub on the EE
    };

    struct MtvuItem
    {
        MtvuOp op = MtvuOp::Gif;
        std::vector<uint8_t> data;
        uint64_t regs[7] = {};
        const uint8_t *ptr = nullptr;
    };

    // claude-dmapool: free DMA byte buffers kept for reuse (capacity and committed pages kept).
    struct DmaBufPool
    {
        static constexpr size_t kMinKeep = 64u * 1024u;          // smaller ones: the heap handles them well
        static constexpr size_t kMaxKeepBytes = 96u * 1024u * 1024u;
        static constexpr size_t kMaxKeepCount = 32u;
        std::mutex mutex;
        std::vector<std::vector<uint8_t>> free;
        std::vector<std::chrono::steady_clock::time_point> since; // claude-bufage: when free[i] was put back
        std::chrono::steady_clock::time_point lastSweep{};
        size_t keptBytes = 0;
        uint64_t aged = 0, agedBytes = 0;

        static int maxAge()
        {
            static const int age = []
            {
                const char *v = std::getenv("PS2X_DMA_POOL_AGE");
                const int a = v && *v ? std::max(0, std::atoi(v)) : 30;
                if (a > 0)
                    std::fprintf(stderr, "[dma-pool] buffers unused for %d s are given back (PS2X_DMA_POOL_AGE=0 = never)\n", a);
                else
                    std::fprintf(stderr, "[dma-pool] unused buffers are kept (PS2X_DMA_POOL_AGE=0)\n");
                return a;
            }();
            return age;
        }
        std::atomic<uint64_t> lastSize[3]{};

        static bool enabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_DMA_POOL");
                const bool e = !(v && v[0] == '0');
                std::fprintf(stderr, "[dma-pool] %s\n", e ? "DMA buffers for the VU1/GIF worker are reused (PS2X_DMA_POOL=0 = off)"
                                                         : "off (PS2X_DMA_POOL=0)");
                return e;
            }();
            return on;
        }

        // An empty buffer with at least 'want' bytes of capacity when one is free.
        std::vector<uint8_t> take(size_t want)
        {
            std::vector<uint8_t> v;
            {
                std::lock_guard<std::mutex> lock(mutex);
                // Smallest that fits, else the largest (it grows once).
                size_t best = free.size();
                for (size_t i = 0; i < free.size(); ++i)
                {
                    const size_t c = free[i].capacity();
                    if (best == free.size())
                        best = i;
                    else
                    {
                        const size_t b = free[best].capacity();
                        const bool fits = c >= want, bestFits = b >= want;
                        if ((fits && (!bestFits || c < b)) || (!fits && !bestFits && c > b))
                            best = i;
                    }
                }
                if (best != free.size())
                {
                    v = std::move(free[best]);
                    free[best] = std::move(free.back());
                    free.pop_back();
                    since[best] = since.back();
                    since.pop_back();
                    keptBytes -= v.capacity();
                }
            }
            v.clear();
            if (v.capacity() < want)
                v.reserve(want);
            return v;
        }

        void give(std::vector<uint8_t> &&v)
        {
            const size_t c = v.capacity();
            if (c < kMinKeep)
                return;
            std::vector<std::vector<uint8_t>> old; // claude-bufage: freed after the lock
            const int age = maxAge();
            const auto now = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (age > 0 && now - lastSweep >= std::chrono::seconds(2))
                {
                    lastSweep = now;
                    for (size_t i = free.size(); i-- > 0u;)
                        if (now - since[i] >= std::chrono::seconds(age))
                        {
                            const size_t b = free[i].capacity();
                            keptBytes -= b;
                            ++aged;
                            agedBytes += b;
                            old.push_back(std::move(free[i]));
                            free[i] = std::move(free.back());
                            free.pop_back();
                            since[i] = since.back();
                            since.pop_back();
                        }
                    if (!old.empty())
                        std::fprintf(stderr, "[dma-pool] gave back %zu unused buffers; so far %llu, %.1f MB; kept %zu, %.1f MB\n", old.size(),
                                     static_cast<unsigned long long>(aged), agedBytes / 1048576.0, free.size(), keptBytes / 1048576.0);
                }
                if (free.size() < kMaxKeepCount && keptBytes + c <= kMaxKeepBytes)
                {
                    keptBytes += c;
                    free.push_back(std::move(v));
                    since.push_back(now);
                    return;
                }
            }
        }
    };
    DmaBufPool &dmaPool()
    {
        static DmaBufPool *pool = new DmaBufPool(); // never destroyed
        return *pool;
    }

    struct MtvuJob
    {
        uint64_t seq = 0;
        uint32_t vu0Fbrst = 0;
        bool mark = false;
        size_t bytes = 0;
        std::vector<MtvuItem> items;

        void addData(MtvuOp op, std::vector<uint8_t> &&data)
        {
            bytes += data.size();
            MtvuItem item;
            item.op = op;
            item.data = std::move(data);
            items.push_back(std::move(item));
        }
        void addCopy(MtvuOp op, const uint8_t *src, uint32_t size)
        {
            if (size >= DmaBufPool::kMinKeep && DmaBufPool::enabled())
            {
                std::vector<uint8_t> v = dmaPool().take(size);
                v.insert(v.end(), src, src + size);
                addData(op, std::move(v));
                return;
            }
            addData(op, std::vector<uint8_t>(src, src + size));
        }
        void addOp(MtvuOp op)
        {
            MtvuItem item;
            item.op = op;
            items.push_back(std::move(item));
        }
    };

    thread_local bool t_mtvuWorker = false;

    bool mtvuEnvFlag(const char *name, bool defaultValue)
    {
        const char *v = std::getenv(name);
        if (!v || !*v)
            return defaultValue;
        return v[0] != '0';
    }

    const bool g_mtvuEnabled = mtvuEnvFlag("PS2X_MTVU", true);
    const bool g_mtvuStrict = mtvuEnvFlag("PS2X_MTVU_STRICT", false);
    std::atomic<bool> g_mtvuStarted{false};

    uint32_t (*g_mtvuFbrstFn)(void *) = nullptr;
    void *g_mtvuFbrstUser = nullptr;

    // GS front thread (claude-gsfront; PS2X_GSFRONT=0 turns it off).
    //
    // The MTVU worker used to run GS::processGIFPacket itself for every packet the GIF
    // arbiter emits - about a fifth of the worker's time in busy field scenes, where the
    // worker is the frame-rate limit. Now the worker copies each such packet, and the
    // VSync marks, flip-history snapshots and HLE GS register writes that sit between them
    // in its stream, into one FIFO, and this thread runs them in exactly that order. The
    // worker never reads GS frontend state. Mtvu::sync and Mtvu::idle also wait for / check
    // this FIFO, so an EE-side access still sees the GS state of all work submitted before
    // it, as before. PS2X_GSFRONT_AHEAD (default 1) is how many VSync marks may wait here.
    thread_local bool t_gsFrontThread = false;
    const bool g_gsFrontEnabled = mtvuEnvFlag("PS2X_GSFRONT", true);

}
// claude-vu1mt (vu_core.cpp)
extern int g_ps2xVu1parPending;
void ps2x_vu1parDrain();
void ps2x_vu1parFeed(void *slot, void (*fn)(void *, const uint8_t *, uint32_t), void *user);
namespace
{
    class GsFront
    {
    public:
        enum Kind : uint32_t
        {
            Packet = 0,
            VsyncMark,
            HistoryFlip,
            GsWriteReg,
            Vu1Slot, // claude-vu1mt: the packets of a VU1 run on a helper thread
        };

        static GsFront &get()
        {
            static GsFront *instance = new GsFront(); // never destroyed (see stop())
            return *instance;
        }

        void (*m_packetFn)(void *, const uint8_t *, uint32_t) = nullptr;
        void *m_packetUser = nullptr;
        void (*m_writeRegFn)(void *, uint8_t, uint64_t) = nullptr;
        void *m_writeRegUser = nullptr;

        // Only the MTVU worker hands work over; every other caller runs it directly (after
        // having synced, which drains this FIFO).
        bool usable() const
        {
            return g_gsFrontEnabled && t_mtvuWorker && !t_gsFrontThread && m_packetFn != nullptr && !m_stopped;
        }

        bool started() const { return m_started.load(std::memory_order_acquire); }

        // Worker only: records are staged without a lock and handed over in batches
        // (publish), at the end of every MTVU job - before the job is marked complete, so a
        // sync still covers them - and after VSync marks, flips and every 256 KB.
        void append(uint32_t kind, uint32_t size, uint64_t a, uint64_t b, const void *payload)
        {
            ensureStarted();
            const size_t padded = (static_cast<size_t>(size) + 15u) & ~static_cast<size_t>(15u);
            const Header h{kind, size, a, b, 0u};
            const uint8_t *hp = reinterpret_cast<const uint8_t *>(&h);
            m_stage.insert(m_stage.end(), hp, hp + sizeof(h));
            if (size != 0u && payload)
            {
                const uint8_t *pp = static_cast<const uint8_t *>(payload);
                m_stage.insert(m_stage.end(), pp, pp + size);
            }
            else
                m_stage.insert(m_stage.end(), size, uint8_t{0});
            if (padded != size)
                m_stage.insert(m_stage.end(), padded - size, uint8_t{0});
            ++m_stageRecords;
            if (kind == VsyncMark)
                ++m_stageMarks;
            if ((kind != Packet && kind != Vu1Slot) || m_stage.size() >= kPublishBytes)
                publish();
        }

        void publish()
        {
            if (m_stageRecords == 0u)
                return;
            std::unique_lock<std::mutex> lock(m_mutex);
            const auto mustWait = [&]
            { return m_pendingBytes > kMaxBytes || (m_stageMarks != 0u && m_pendingMarks >= m_maxMarks); };
            if (mustWait())
            {
                const auto t0 = std::chrono::steady_clock::now();
                ++m_waiters;
                m_doneCv.wait(lock, [&] { return !mustWait(); });
                --m_waiters;
                ++m_producerWaits;
                m_producerWaitNs += static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            }
            m_pendingBytes += m_stage.size();
            m_pendingMarks += m_stageMarks;
            if (m_buf.empty())
                m_buf.swap(m_stage);
            else
                m_buf.insert(m_buf.end(), m_stage.begin(), m_stage.end());
            m_stage.clear();
            m_appended.store(m_appended.load(std::memory_order_relaxed) + m_stageRecords, std::memory_order_release);
            m_stageRecords = 0u;
            m_stageMarks = 0u;
            const bool wake = m_sleeping;
            lock.unlock();
            if (wake)
                m_workCv.notify_one();
        }

        bool idle() const
        {
            return m_done.load(std::memory_order_acquire) >= m_appended.load(std::memory_order_acquire);
        }

        void sync()
        {
            const uint64_t target = m_appended.load(std::memory_order_acquire);
            if (m_done.load(std::memory_order_acquire) >= target)
                return;
            for (int i = 0; i < 2000; ++i)
            {
                if (m_done.load(std::memory_order_acquire) >= target)
                    return;
                _mm_pause();
            }
            std::unique_lock<std::mutex> lock(m_mutex);
            ++m_waiters;
            m_doneCv.wait(lock, [&] { return m_done.load(std::memory_order_acquire) >= target; });
            --m_waiters;
        }

        void stop()
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (!m_threadStarted || m_stopping)
                    return;
                m_stopping = true;
            }
            m_workCv.notify_all();
            if (m_thread.joinable())
                m_thread.join();
            m_stopped = true;
            std::fprintf(stderr, "[gsfront] stopped\n");
        }

    private:
        struct Header
        {
            uint32_t kind;
            uint32_t size;
            uint64_t a;
            uint64_t b;
            uint64_t unused;
        };
        static_assert(sizeof(Header) % 16u == 0u, "keeps payloads 16-byte aligned");
        static constexpr size_t kMaxBytes = 32u * 1024u * 1024u;
        static constexpr size_t kPublishBytes = 256u * 1024u;

        void ensureStarted()
        {
            if (m_started.load(std::memory_order_acquire))
                return;
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_threadStarted)
                return;
            const char *ahead = std::getenv("PS2X_GSFRONT_AHEAD");
            if (ahead && *ahead)
                m_maxMarks = static_cast<uint32_t>(std::clamp<long>(std::strtol(ahead, nullptr, 10), 1, 8));
            m_buf.reserve(1u << 20);
            m_stage.reserve(1u << 20);
            m_lastReport = std::chrono::steady_clock::now();
            m_thread = std::thread([this] { loop(); });
            m_threadStarted = true;
            std::fprintf(stderr, "[gsfront] GS packet thread started (ahead=%u); PS2X_GSFRONT=0 turns it off\n", m_maxMarks);
            m_started.store(true, std::memory_order_release);
        }

        void runOne(const Header &h, const uint8_t *payload)
        {
            switch (h.kind)
            {
            case Packet:
                m_packetFn(m_packetUser, payload, h.size);
                ++m_packets;
                m_packetBytes += h.size;
                break;
            case Vu1Slot:
                ps2x_vu1parFeed(reinterpret_cast<void *>(static_cast<uintptr_t>(h.a)), m_packetFn, m_packetUser);
                ++m_packets;
                break;
            case VsyncMark:
            {
                uint64_t regs[7];
                std::memcpy(regs, payload, sizeof(regs));
                ps2x_gsVsyncMarkValues(regs);
                break;
            }
            case HistoryFlip:
                ps2x_gsSyncAll();
                historyFlipNow(reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(h.a)), static_cast<uint32_t>(h.b));
                break;
            case GsWriteReg:
                if (m_writeRegFn)
                    m_writeRegFn(m_writeRegUser, static_cast<uint8_t>(h.a), h.b);
                break;
            }
        }

        void loop()
        {
            t_mtvuWorker = true; // GS calls made here must neither sync nor defer to the MTVU worker
            t_gsFrontThread = true;
            ThreadNaming::SetCurrentThreadName("GSFrontThread");
            raiseThread();
            ps2x_prof::registerCurrentThread("gsfront");
            std::vector<uint8_t> work;
            work.reserve(1u << 20);
            for (;;)
            {
                uint64_t upto = 0;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    if (!m_stopping && m_buf.empty())
                    {
                        m_sleeping = true;
                        m_workCv.wait(lock, [&] { return m_stopping || !m_buf.empty(); });
                        m_sleeping = false;
                    }
                    if (m_buf.empty())
                        break; // stopping and drained
                    work.swap(m_buf);
                    upto = m_appended.load(std::memory_order_relaxed);
                }
                const auto t0 = std::chrono::steady_clock::now();
                uint32_t marks = 0;
                size_t pos = 0;
                while (pos + sizeof(Header) <= work.size())
                {
                    Header h;
                    std::memcpy(&h, work.data() + pos, sizeof(h));
                    const size_t padded = (static_cast<size_t>(h.size) + 15u) & ~static_cast<size_t>(15u);
                    try
                    {
                        runOne(h, work.data() + pos + sizeof(Header));
                    }
                    catch (const std::exception &e)
                    {
                        logError(e.what());
                    }
                    catch (...)
                    {
                        logError("unknown exception");
                    }
                    if (h.kind == VsyncMark)
                        ++marks;
                    pos += sizeof(Header) + padded;
                }
                const size_t bytes = work.size();
                work.clear();
                const auto t1 = std::chrono::steady_clock::now();
                m_busyNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                bool wake = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_pendingBytes -= bytes;
                    m_pendingMarks -= marks;
                    m_done.store(upto, std::memory_order_release);
                    wake = m_waiters != 0u;
                }
                if (wake)
                    m_doneCv.notify_all();
                maybeReport(t1);
            }
        }

        void maybeReport(std::chrono::steady_clock::time_point now)
        {
            if (now - m_lastReport < std::chrono::seconds(10))
                return;
            const double secs = std::chrono::duration<double>(now - m_lastReport).count();
            m_lastReport = now;
            uint64_t waits, waitNs;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                waits = m_producerWaits;
                waitNs = m_producerWaitNs;
                m_producerWaits = m_producerWaitNs = 0u;
            }
            std::fprintf(stderr, "[gsfront] %.1fs busy %.0f%% packets=%llu data=%.1fMB worker-waits=%llu (%.0fms)\n",
                         secs, 100.0 * static_cast<double>(m_busyNs) / (secs * 1e9),
                         static_cast<unsigned long long>(m_packets), static_cast<double>(m_packetBytes) / (1024.0 * 1024.0),
                         static_cast<unsigned long long>(waits), static_cast<double>(waitNs) / 1e6);
            m_busyNs = m_packets = m_packetBytes = 0u;
        }

        void logError(const char *what)
        {
            if (m_errorLogs < 50u)
            {
                ++m_errorLogs;
                std::fprintf(stderr, "[gsfront] caught an exception: %s\n", what);
            }
        }

        std::mutex m_mutex;
        std::condition_variable m_workCv;
        std::condition_variable m_doneCv;
        std::vector<uint8_t> m_buf; // under m_mutex
        std::vector<uint8_t> m_stage; // MTVU worker only
        uint64_t m_stageRecords = 0;  // MTVU worker only
        uint32_t m_stageMarks = 0;    // MTVU worker only
        std::thread m_thread;
        std::atomic<bool> m_started{false};
        bool m_threadStarted = false;  // under m_mutex
        bool m_stopping = false;       // under m_mutex
        std::atomic<bool> m_stopped{false};
        bool m_sleeping = false;       // under m_mutex
        uint32_t m_waiters = 0;        // under m_mutex
        size_t m_pendingBytes = 0;     // under m_mutex
        uint32_t m_pendingMarks = 0;   // under m_mutex
        uint32_t m_maxMarks = 1;
        std::atomic<uint64_t> m_appended{0}; // written under m_mutex
        std::atomic<uint64_t> m_done{0};
        uint64_t m_producerWaits = 0, m_producerWaitNs = 0; // under m_mutex
        // GS front thread only
        uint64_t m_busyNs = 0, m_packets = 0, m_packetBytes = 0;
        uint32_t m_errorLogs = 0;
        std::chrono::steady_clock::time_point m_lastReport{};
    };

    class Mtvu
    {
    public:
        static Mtvu &get()
        {
            // Never destroyed: the worker is stopped explicitly (ps2x_mtvuShutdown).
            static Mtvu *instance = new Mtvu();
            return *instance;
        }

        void ensureStarted(PS2Memory *memory)
        {
            if (g_mtvuStarted.load(std::memory_order_acquire))
                return;
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_threadStarted)
                return;
            const char *ahead = std::getenv("PS2X_MTVU_AHEAD");
            if (ahead && *ahead)
            {
                const long v = std::strtol(ahead, nullptr, 10);
                m_maxMarks = static_cast<uint32_t>(std::clamp<long>(v, 1, 8));
            }
            m_memory = memory;
            m_lastReport = std::chrono::steady_clock::now();
            m_thread = std::thread([this] { workerLoop(); });
            m_threadStarted = true;
            std::fprintf(stderr, "[mtvu] VIF1/VU1/GIF worker started (ahead=%u strict=%d)\n",
                         m_maxMarks, g_mtvuStrict ? 1 : 0);
            g_mtvuStarted.store(true, std::memory_order_release);
        }

        void submit(MtvuJob &&job)
        {
            static thread_local bool raised = false;
            if (!raised) // the game thread
            {
                raised = true;
                raiseThread();
            }
            if (g_mtvuFbrstFn)
                job.vu0Fbrst = g_mtvuFbrstFn(g_mtvuFbrstUser);
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_stopping)
            {
                lock.unlock();
                runInline(job);
                return;
            }
            const auto mustWait = [&]
            {
                return m_queuedBytes > kMaxQueuedBytes || (job.mark && m_queuedMarks >= m_maxMarks);
            };
            if (mustWait())
            {
                const auto t0 = std::chrono::steady_clock::now();
                ++m_doneWaiters;
                m_doneCv.wait(lock, [&] { return !mustWait(); });
                --m_doneWaiters;
                ++m_backpressureCount;
                m_backpressureNs += static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            }
            job.seq = ++m_nextSeq;
            m_queuedBytes += job.bytes;
            if (job.mark)
                ++m_queuedMarks;
            ++m_jobCount;
            m_byteCount += job.bytes;
            m_queue.push_back(std::move(job));
            m_submitted.store(m_nextSeq, std::memory_order_release);
            const bool wake = m_workerSleeping;
            lock.unlock();
            if (wake)
                m_workCv.notify_one();
            maybeReport();
        }

        bool idle() const
        {
            return m_completed.load(std::memory_order_acquire) >= m_submitted.load(std::memory_order_acquire) &&
                   (!GsFront::get().started() || GsFront::get().idle());
        }

        // Waits for the worker and then for the GS front thread (claude-gsfront): the worker
        // hands GS work over before it marks a job complete.
        void sync(int reason)
        {
            const uint64_t target = m_submitted.load(std::memory_order_acquire);
            const bool front = GsFront::get().started();
            if (m_completed.load(std::memory_order_acquire) >= target && (!front || GsFront::get().idle()))
                return;
            const auto t0 = std::chrono::steady_clock::now();
            bool done = false;
            for (int i = 0; i < 2000; ++i)
            {
                if (m_completed.load(std::memory_order_acquire) >= target)
                {
                    done = true;
                    break;
                }
                _mm_pause();
            }
            if (!done)
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                ++m_doneWaiters;
                m_doneCv.wait(lock, [&] { return m_completed.load(std::memory_order_acquire) >= target; });
                --m_doneWaiters;
            }
            if (GsFront::get().started())
                GsFront::get().sync();
            const uint64_t ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            const int r = (reason >= 0 && reason < kMtvuReasonCount) ? reason : kMtvuExternal;
            m_syncCount[r].fetch_add(1, std::memory_order_relaxed);
            m_syncNs[r].fetch_add(ns, std::memory_order_relaxed);
        }

        void shutdown()
        {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (!m_threadStarted || m_stopping)
                    return;
                m_stopping = true;
            }
            m_workCv.notify_all();
            if (m_thread.joinable())
                m_thread.join();
            std::fprintf(stderr, "[mtvu] worker stopped\n");
        }

        uint32_t jobFbrst() const { return m_jobFbrst; }

        void noteStopBits(uint32_t bits)
        {
            if (bits != 0u && !m_stopBitsLogged.exchange(true))
                std::fprintf(stderr, "[mtvu] VU1 stopped by its D/T bit (VPU_STAT bits %03x) on the worker; "
                                     "this build does not forward those VPU_STAT bits to the EE\n",
                             bits);
        }

    private:
        static constexpr size_t kMaxQueuedBytes = 64u * 1024u * 1024u;

        void runInline(MtvuJob &job)
        {
            // Only after shutdown: run on the calling thread as the old code did.
            process(job);
        }

        void process(MtvuJob &job)
        {
            PS2Memory &mem = *m_memory;
            m_jobFbrst = job.vu0Fbrst;
            for (MtvuItem &item : job.items)
            {
                try
                {
                    switch (item.op)
                    {
                    case MtvuOp::Gif:
                        mem.submitGifPacket(GifPathId::Path3, item.data.data(), static_cast<uint32_t>(item.data.size()), false);
                        break;
                    case MtvuOp::Vif1:
                        mem.processVIF1Data(item.data.data(), static_cast<uint32_t>(item.data.size()));
                        break;
                    case MtvuOp::ArbiterDrain:
                        if (mem.m_gifArbiter)
                            mem.m_gifArbiter->drain();
                        break;
                    case MtvuOp::VsyncMark:
                        if (GsFront::get().usable())
                            GsFront::get().append(GsFront::VsyncMark, sizeof(item.regs), 0u, 0u, item.regs);
                        else
                            ps2x_gsVsyncMarkValues(item.regs);
                        break;
                    case MtvuOp::HistoryFlip:
                        if (GsFront::get().usable())
                            GsFront::get().append(GsFront::HistoryFlip, 0u, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(item.ptr)),
                                                  item.regs[0], nullptr);
                        else
                        {
                            ps2x_gsSyncAll();
                            historyFlipNow(item.ptr, static_cast<uint32_t>(item.regs[0]));
                        }
                        break;
                    case MtvuOp::GsWriteReg:
                        if (m_gsWriteRegFn && GsFront::get().usable())
                        {
                            GsFront::get().m_writeRegFn = m_gsWriteRegFn;
                            GsFront::get().m_writeRegUser = m_gsWriteRegUser;
                            GsFront::get().append(GsFront::GsWriteReg, 0u, item.regs[0], item.regs[1], nullptr);
                        }
                        else if (m_gsWriteRegFn)
                            m_gsWriteRegFn(m_gsWriteRegUser, static_cast<uint8_t>(item.regs[0]), item.regs[1]);
                        break;
                    }
                }
                catch (const std::exception &e)
                {
                    logWorkerError(e.what());
                }
                catch (...)
                {
                    logWorkerError("unknown exception");
                }
            }
            if (g_ps2xVu1parPending != 0)
                ps2x_vu1parDrain();
            if (t_mtvuWorker)
                GsFront::get().publish(); // before this job counts as complete
        }

        void logWorkerError(const char *what)
        {
            if (m_errorLogs < 50u)
            {
                ++m_errorLogs;
                std::fprintf(stderr, "[mtvu] worker caught an exception: %s\n", what);
            }
        }

        void workerLoop()
        {
            t_mtvuWorker = true;
            ThreadNaming::SetCurrentThreadName("MTVUThread");
            raiseThread();
            if (const char *p = std::getenv("PS2X_MTVU_PRIORITY"); p && *p) // claude-steady
            {
                const int priority = std::atoi(p);
                const int ok = SetThreadPriority(GetCurrentThread(), priority);
                std::fprintf(stderr, "[mtvu] worker thread priority %d (%s)\n", priority, ok ? "set" : "failed");
            }
            ps2x_prof::registerCurrentThread("mtvu");
            for (;;)
            {
                MtvuJob job;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    if (!m_stopping && m_queue.empty())
                    {
                        m_workerSleeping = true;
                        m_workCv.wait(lock, [&] { return m_stopping || !m_queue.empty(); });
                        m_workerSleeping = false;
                    }
                    if (m_queue.empty())
                        break; // stopping and drained
                    job = std::move(m_queue.front());
                    m_queue.pop_front();
                }
                const auto t0 = std::chrono::steady_clock::now();
                process(job);
                const uint64_t ns = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
                bool wakeWaiters = false;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_queuedBytes -= job.bytes;
                    if (job.mark)
                        --m_queuedMarks;
                    m_busyNs += ns;
                    m_completed.store(job.seq, std::memory_order_release);
                    wakeWaiters = m_doneWaiters != 0u;
                }
                if (wakeWaiters)
                    m_doneCv.notify_all();
                if (DmaBufPool::enabled())
                    for (MtvuItem &item : job.items)
                        dmaPool().give(std::move(item.data));
            }
        }

        void maybeReport()
        {
            // Called with no lock held, on the EE thread.
            const auto now = std::chrono::steady_clock::now();
            if (now - m_lastReport < std::chrono::seconds(10))
                return;
            const double secs = std::chrono::duration<double>(now - m_lastReport).count();
            m_lastReport = now;
            uint64_t busyNs, jobs, bytes, bpCount, bpNs;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                busyNs = m_busyNs;
                jobs = m_jobCount;
                bytes = m_byteCount;
                bpCount = m_backpressureCount;
                bpNs = m_backpressureNs;
                m_busyNs = m_jobCount = m_byteCount = m_backpressureCount = m_backpressureNs = 0u;
            }
            char line[1024];
            int n = std::snprintf(line, sizeof(line),
                                  "[mtvu] %.1fs worker busy %.0f%% jobs=%llu data=%.1fMB ahead-waits=%llu (%.0fms) syncs:",
                                  secs, 100.0 * static_cast<double>(busyNs) / (secs * 1e9),
                                  static_cast<unsigned long long>(jobs), static_cast<double>(bytes) / (1024.0 * 1024.0),
                                  static_cast<unsigned long long>(bpCount), static_cast<double>(bpNs) / 1e6);
            for (int r = 0; r < kMtvuReasonCount && n > 0 && n < static_cast<int>(sizeof(line)); ++r)
            {
                const uint64_t c = m_syncCount[r].exchange(0, std::memory_order_relaxed);
                const uint64_t ns = m_syncNs[r].exchange(0, std::memory_order_relaxed);
                if (c != 0u)
                    n += std::snprintf(line + n, sizeof(line) - static_cast<size_t>(n), " %s=%llu(%.0fms)",
                                       kMtvuReasonNames[r], static_cast<unsigned long long>(c), static_cast<double>(ns) / 1e6);
            }
            std::fprintf(stderr, "%s\n", line);
        }

    public:
        void (*m_gsWriteRegFn)(void *, uint8_t, uint64_t) = nullptr;
        void *m_gsWriteRegUser = nullptr;

    private:
        std::mutex m_mutex;
        std::condition_variable m_workCv;
        std::condition_variable m_doneCv;
        std::deque<MtvuJob> m_queue;
        std::thread m_thread;
        bool m_threadStarted = false;
        bool m_stopping = false;
        bool m_workerSleeping = false; // under m_mutex
        uint32_t m_doneWaiters = 0;    // under m_mutex
        PS2Memory *m_memory = nullptr;
        uint64_t m_nextSeq = 0;
        std::atomic<uint64_t> m_submitted{0};
        std::atomic<uint64_t> m_completed{0};
        size_t m_queuedBytes = 0;
        uint32_t m_queuedMarks = 0;
        uint32_t m_maxMarks = 2;
        uint32_t m_jobFbrst = 0;
        uint32_t m_errorLogs = 0;
        std::atomic<bool> m_stopBitsLogged{false};
        // statistics (PS2X log, every 10 s)
        std::chrono::steady_clock::time_point m_lastReport{};
        uint64_t m_busyNs = 0, m_jobCount = 0, m_byteCount = 0, m_backpressureCount = 0, m_backpressureNs = 0;
        std::atomic<uint64_t> m_syncCount[kMtvuReasonCount] = {};
        std::atomic<uint64_t> m_syncNs[kMtvuReasonCount] = {};
    };

    // True when this EE-side access must first wait for the worker.
    inline bool mtvuMustSync()
    {
        return g_mtvuStarted.load(std::memory_order_relaxed) && !t_mtvuWorker;
    }

    inline void mtvuSync(int reason)
    {
        if (mtvuMustSync())
            Mtvu::get().sync(reason);
    }

    // Work is handed to the worker only from EE-side callers.
    inline bool mtvuSubmitEnabled()
    {
        return g_mtvuEnabled && !t_mtvuWorker;
    }

    inline bool isVu1Address(uint32_t physAddr)
    {
        return physAddr >= PS2_VU1_CODE_BASE && physAddr < PS2_VU1_DATA_BASE + PS2_VU1_DATA_SIZE;
    }

    // An EE write to the GS privileged register bank at 0x12001000. CSR writes only
    // interact with the worker when they clear SIGNAL/FINISH (bits 0-1, which the GS sets
    // from the worker) or request FLUSH/RESET (bits 8-9); IMR is never read by the worker.
    // dwordOffset: 0 = low dword (or a 64-bit write), 4 = high dword.
    inline bool gsPrivWriteNeedsSync(uint32_t regOff, uint32_t dwordOffset, uint64_t value)
    {
        if (regOff < 0x1000u)
            return false;
        if (regOff == 0x1000u)
            return dwordOffset == 0u && (value & 0x303ull) != 0u;
        if (regOff == 0x1010u)
            return false;
        return true;
    }
}

// claude-gsfront: the GIF arbiter's packet function (ps2_runtime_fusion.cpp). On the MTVU
// worker the packet is queued for the GS front thread (true); elsewhere it is not (false)
// and the caller processes it, which is safe because every EE-side path that drains the
// arbiter has synced first.
void ps2x_gsfrontSetPacketFn(void (*fn)(void *, const uint8_t *, uint32_t), void *user)
{
    mtvuSync(kMtvuExternal);
    GsFront::get().m_packetUser = user;
    GsFront::get().m_packetFn = fn;
}

bool ps2x_gsfrontQueuePacket(const uint8_t *data, uint32_t size)
{
    GsFront &front = GsFront::get();
    if (!front.usable() || !data || size == 0u)
        return false;
    front.append(GsFront::Packet, size, 0u, 0u, data);
    return true;
}

// ---- claude-vu1mt
void ps2x_mtvuHelperThread(const char *name)
{
    t_mtvuWorker = true; // as on the GS front thread: never syncs, never hands work over
    t_gsFrontThread = true;
    ThreadNaming::SetCurrentThreadName(name);
    raiseThread();
    static char names[8][16];
    static std::atomic<uint32_t> count{0};
    const uint32_t i = count.fetch_add(1u) & 7u;
    std::snprintf(names[i], sizeof(names[i]), "%s", name);
    ps2x_prof::registerCurrentThread(names[i]);
}

void ps2x_gsfrontPublish()
{
    GsFront::get().publish();
}

void ps2x_gsfrontAppendSlot(void *slot)
{
    GsFront::get().append(GsFront::Vu1Slot, 0u, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slot)), 0u, nullptr);
}

bool ps2x_vu1parUsable(PS2Memory *memory)
{
    return GsFront::get().usable() && memory->m_gifArbiter && memory->m_gifArbiter->empty();
}

void ps2x_mtvuSync(int reason)
{
    mtvuSync(reason);
}

bool ps2x_mtvuOnWorkerThread()
{
    return t_mtvuWorker;
}

bool ps2x_mtvuActive()
{
    return g_mtvuStarted.load(std::memory_order_acquire);
}

uint32_t ps2x_mtvuJobVu0Fbrst()
{
    return Mtvu::get().jobFbrst();
}

void ps2x_mtvuNoteVu1StopBits(uint32_t bits)
{
    Mtvu::get().noteStopBits(bits);
}

void ps2x_mtvuSetEeFbrstProvider(uint32_t (*fn)(void *), void *user)
{
    g_mtvuFbrstFn = fn;
    g_mtvuFbrstUser = user;
}

void ps2x_mtvuSetGsWriteRegister(void (*fn)(void *, uint8_t, uint64_t), void *user)
{
    Mtvu::get().m_gsWriteRegFn = fn;
    Mtvu::get().m_gsWriteRegUser = user;
}

// GS::writeRegister from an EE-side HLE stub: queued behind the GIF traffic submitted
// before it, like the GIF DMA the real libgraph call uses. False = run it now.
bool ps2x_mtvuDeferGsWriteRegister(uint8_t reg, uint64_t value)
{
    if (!mtvuMustSync() || !Mtvu::get().m_gsWriteRegFn)
        return false;
    MtvuJob job;
    MtvuItem item;
    item.op = MtvuOp::GsWriteReg;
    item.regs[0] = reg;
    item.regs[1] = value;
    job.items.push_back(std::move(item));
    Mtvu::get().submit(std::move(job));
    return true;
}

// VBlank presentation mark: queued behind the work submitted before it. False = push it now.
bool ps2x_mtvuDeferVsyncMark(const uint64_t regs[7])
{
    if (!mtvuMustSync())
        return false;
    MtvuJob job;
    job.mark = true;
    MtvuItem item;
    item.op = MtvuOp::VsyncMark;
    std::memcpy(item.regs, regs, sizeof(item.regs));
    job.items.push_back(std::move(item));
    Mtvu::get().submit(std::move(job));
    return true;
}

void ps2x_mtvuShutdown()
{
    if (!g_mtvuStarted.load(std::memory_order_acquire) || t_mtvuWorker)
        return;
    Mtvu::get().sync(kMtvuExternal);
    Mtvu::get().shutdown();
    GsFront::get().stop();
}

// Called on every display flip (Stubs/GS.cpp) with the current GS VRAM. With the MTVU
// worker running, the copy is taken on the worker once the GS work submitted before the
// flip is done - the same VRAM state the synchronous path copied.
void ps2x_gifHistoryFlip(const uint8_t *vram, uint32_t vramBytes)
{
    if (!g_gifHistoryOn || !vram)
        return;
    if (mtvuMustSync())
    {
        MtvuJob job;
        MtvuItem item;
        item.op = MtvuOp::HistoryFlip;
        item.ptr = vram;
        item.regs[0] = vramBytes;
        job.items.push_back(std::move(item));
        Mtvu::get().submit(std::move(job));
        return;
    }
    historyFlipNow(vram, vramBytes);
}
#include <vector>

namespace
{
    inline void inRange(uint32_t offset, size_t bytes, size_t regionSize, const char *op, uint32_t address)
    {
        if (static_cast<uint64_t>(offset) + static_cast<uint64_t>(bytes) > static_cast<uint64_t>(regionSize))
        {
            throw std::runtime_error(std::string(op) + " out-of-bounds at address: 0x" + std::to_string(address));
        }
    }

    template <typename T>
    inline T loadScalar(const uint8_t *base, uint32_t offset, size_t regionSize, const char *op, uint32_t address)
    {
        inRange(offset, sizeof(T), regionSize, op, address);
        T value{};
        std::memcpy(&value, base + offset, sizeof(T));
        return value;
    }

    template <typename T>
    inline void storeScalar(uint8_t *base, uint32_t offset, size_t regionSize, T value, const char *op, uint32_t address)
    {
        inRange(offset, sizeof(T), regionSize, op, address);
        std::memcpy(base + offset, &value, sizeof(T));
    }

    inline bool isGsPrivReg(uint32_t addr)
    {
        return Ps2AddressInRange(addr, PS2_GS_PRIV_REG_BASE, PS2_GS_PRIV_REG_SIZE);
    }

    inline bool isIoRegister(uint32_t addr)
    {
        return Ps2AddressInRange(addr, PS2_IO_BASE, PS2_IO_SIZE);
    }

    inline uint64_t *gsRegPtr(GSRegisters &gs, uint32_t addr)
    {
        // Support both 64-bit base offsets and +4 dword aliases.
        uint32_t off = (addr - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        switch (off)
        {
        case 0x0000:
            return &gs.pmode;
        case 0x0010:
            return &gs.smode1;
        case 0x0020:
            return &gs.smode2;
        case 0x0030:
            return &gs.srfsh;
        case 0x0040:
            return &gs.synch1;
        case 0x0050:
            return &gs.synch2;
        case 0x0060:
            return &gs.syncv;
        case 0x0070:
            return &gs.dispfb1;
        case 0x0080:
            return &gs.display1;
        case 0x0090:
            return &gs.dispfb2;
        case 0x00A0:
            return &gs.display2;
        case 0x00B0:
            return &gs.extbuf;
        case 0x00C0:
            return &gs.extdata;
        case 0x00D0:
            return &gs.extwrite;
        case 0x00E0:
            return &gs.bgcolor;
        // CSR (offset 0x1000) is intentionally not handled here: it is
        // std::atomic<uint64_t> and no longer converts to uint64_t*. Callers must
        // check for offset 0x1000 themselves and go through writeCsrHalf/
        // writeCsrFull/gs.csr.load() instead of gsRegPtr().
        case 0x1010:
            return &gs.imr;
        case 0x1040:
            return &gs.busdir;
        case 0x1080:
            return &gs.siglblid;
        default:
            return nullptr;
        }
    }

    constexpr uint32_t kGsCsrRegOffset = 0x1000u;

    // Atomically apply a 32-bit write to one half (off=0 low dword, off=4 high
    // dword) of the GS CSR register. Bits 0..1 of the low dword (SIGNAL/FINISH) are
    // write-one-to-clear; everything else is a plain merge. Uses compare_exchange
    // so the whole read-modify-write is a single atomic step -- this register is
    // also touched by the vsync worker (FIELD bit) and the GIF (SIGNAL/FINISH) on
    // other threads, so a load-then-store here would race with them.
    inline void writeCsrHalf(std::atomic<uint64_t> &csr, uint32_t off, uint32_t value)
    {
        constexpr uint32_t kW1cMask = 0x3u;
        uint64_t expected = csr.load();
        uint64_t desired;
        do
        {
            if (off == 0u)
            {
                uint32_t oldLow = static_cast<uint32_t>(expected & 0xFFFFFFFFull);
                uint32_t mergedLow = (oldLow & kW1cMask) | (value & ~kW1cMask);
                desired = (expected & 0xFFFFFFFF00000000ull) | static_cast<uint64_t>(mergedLow);
                desired &= ~static_cast<uint64_t>(value & kW1cMask);
            }
            else
            {
                uint64_t mask = 0xFFFFFFFFull << (off * 8u);
                desired = (expected & ~mask) | (static_cast<uint64_t>(value) << (off * 8u));
            }
        } while (!csr.compare_exchange_weak(expected, desired));
    }

    // GS_CSR bits 16..31 are the read-only REV and ID fields. Retail consoles report ID 0x55 and a
    // revision of 7 or more (PCSX2 reports 0x1B). With 0, Shadow Hearts (sub_00409B10 ->
    // sub_00407FD0) takes its early-GS branch and programs EE Timer 0 with COMP 0x823 instead of
    // 0x249F: its ~1 kHz game clock runs 4.5x fast, and with it the judgement ring needle.
    // PS2X_GS_CSR_REV=0 restores the old behaviour (REV/ID read as written).
    inline uint64_t gsCsrRead(uint64_t value)
    {
        static const bool fixed = []
        {
            const char *env = std::getenv("PS2X_GS_CSR_REV");
            const bool on = !(env && env[0] == '0');
            std::fprintf(stderr, "[gs-csr] REV/ID reads %s (PS2X_GS_CSR_REV)\n", on ? "0x55/0x1B like a retail console" : "as written (old)");
            return on;
        }();
        return fixed ? (value & ~0xFFFF0000ull) | 0x551B0000ull : value;
    }

    // Same as writeCsrHalf but for a full 64-bit CSR write (bits 0..1 are still
    // write-one-to-clear against the current value).
    inline void writeCsrFull(std::atomic<uint64_t> &csr, uint64_t value)
    {
        constexpr uint64_t kW1cMask = 0x3ull;
        uint64_t expected = csr.load();
        uint64_t desired;
        do
        {
            desired = (expected & kW1cMask) | (value & ~kW1cMask);
            desired &= ~(value & kW1cMask);
        } while (!csr.compare_exchange_weak(expected, desired));
    }

    constexpr std::array<uint32_t, 4> kEeTimerBases = {
        0x10000000u,
        0x10000800u,
        0x10001000u,
        0x10001800u,
    };
    constexpr uint32_t kEeTimerCountOffset = 0x00u;
    constexpr uint32_t kEeTimerModeOffset = 0x10u;
    constexpr uint32_t kEeTimerCompareOffset = 0x20u;
    constexpr uint32_t kEeTimerHoldOffset = 0x30u;
    constexpr uint32_t kEeTimerModeClksMask = 0x3u;
    constexpr uint32_t kEeTimerModeConfigMask = 0x3FFu;
    constexpr uint32_t kEeTimerModeStatusMask = 0xC00u;
    constexpr uint32_t kEeTimerModeZret = 1u << 6;
    constexpr uint32_t kEeTimerModeCue = 1u << 7;
    constexpr uint32_t kEeTimerModeCmpe = 1u << 8;
    constexpr uint32_t kEeTimerModeOvfe = 1u << 9;
    constexpr uint32_t kEeTimerModeEquf = 1u << 10;
    constexpr uint32_t kEeTimerModeOvff = 1u << 11;
    constexpr uint64_t kEeClockHz = 294912000ull;
    constexpr std::array<uint64_t, 4> kEeTimerClockHz = {
        147456000ull,
        9216000ull,
        576000ull,
        15734ull,
    };

    inline bool decodeEeTimerRegister(uint32_t address, size_t &timerIndex, uint32_t &offset)
    {
        for (size_t index = 0; index < kEeTimerBases.size(); ++index)
        {
            const uint32_t candidateOffset = address - kEeTimerBases[index];
            if (candidateOffset == kEeTimerCountOffset ||
                candidateOffset == kEeTimerModeOffset ||
                candidateOffset == kEeTimerCompareOffset ||
                (index < 2u && candidateOffset == kEeTimerHoldOffset))
            {
                timerIndex = index;
                offset = candidateOffset;
                return true;
            }
        }
        return false;
    }

    constexpr uint64_t ticksUntilMatch(uint32_t count, uint32_t target)
    {
        const uint32_t distance = (target - count) & 0xFFFFu;
        return distance == 0u ? 0x10000ull : static_cast<uint64_t>(distance);
    }

    struct DmaTagView
    {
        uint16_t qwc = 0;
        uint8_t id = 0;
        bool irq = false;
        uint32_t addr = 0;
        uint32_t upper = 0;
    };

    inline DmaTagView decodeDmaTag(uint64_t tag)
    {
        DmaTagView out{};
        out.qwc = static_cast<uint16_t>(tag & 0xFFFFu);
        out.id = static_cast<uint8_t>((tag >> 28u) & 0x7u);
        out.irq = ((tag >> 31u) & 0x1ull) != 0ull;
        out.addr = static_cast<uint32_t>((tag >> 32u) & 0x7FFFFFFFu);
        out.upper = static_cast<uint32_t>((tag >> 16u) & 0xFFFFu);
        return out;
    }

    inline uint32_t gifTagNloop(uint64_t tagLo)
    {
        return static_cast<uint32_t>(tagLo & 0x7FFFu);
    }

    inline uint8_t gifTagFlg(uint64_t tagLo)
    {
        return static_cast<uint8_t>((tagLo >> 58u) & 0x3u);
    }

    inline uint32_t gifTagNreg(uint64_t tagLo)
    {
        uint32_t nreg = static_cast<uint32_t>((tagLo >> 60u) & 0xFu);
        return nreg == 0u ? 16u : nreg;
    }

}

// Helpers for GS VRAM addressing (PSMCT32 path).
static inline uint32_t gs_vram_offset(uint32_t basePage, uint32_t x, uint32_t y, uint32_t fbw)
{
    // basePage is in 2048-byte units; fbw is in blocks of 64 pixels.
    uint32_t strideBytes = fbw * 64 * 4;
    return basePage * 2048 + y * strideBytes + x * 4;
}

PS2Memory::PS2Memory()
    : m_rdram(nullptr), m_scratchpad(nullptr), iop_ram(nullptr), m_seenGifCopy(false), m_gsVRAM(nullptr)
{
    ps2SetScratchpadHostPtr(nullptr);
}

PS2Memory::~PS2Memory()
{
    ps2x_mtvuShutdown();
    if (m_rdram)
    {
        delete[] m_rdram;
        m_rdram = nullptr;
    }

    if (m_scratchpad)
    {
        ps2SetScratchpadHostPtr(nullptr);
        delete[] m_scratchpad;
        m_scratchpad = nullptr;
    }

    if (m_gsVRAM)
    {
        if (!isExperimentalVram(m_gsVRAM))
            delete[] m_gsVRAM;
        m_gsVRAM = nullptr;
    }

    if (m_vu1Code)
    {
        delete[] m_vu1Code;
        m_vu1Code = nullptr;
    }
    if (m_vu1Data)
    {
        delete[] m_vu1Data;
        m_vu1Data = nullptr;
    }
    if (m_vu0Code)
    {
        delete[] m_vu0Code;
        m_vu0Code = nullptr;
    }
    if (m_vu0Data)
    {
        delete[] m_vu0Data;
        m_vu0Data = nullptr;
    }

    if (iop_ram)
    {
        delete[] iop_ram;
        iop_ram = nullptr;
    }
}

bool PS2Memory::initialize(size_t ramSize)
{
    auto cleanup = [this]()
    {
        delete[] m_rdram;
        delete[] m_scratchpad;
        delete[] iop_ram;
        if (!isExperimentalVram(m_gsVRAM))
            delete[] m_gsVRAM;
        delete[] m_vu0Code;
        delete[] m_vu0Data;
        delete[] m_vu1Code;
        delete[] m_vu1Data;
        m_rdram = nullptr;
        m_scratchpad = nullptr;
        ps2SetScratchpadHostPtr(nullptr);
        iop_ram = nullptr;
        m_gsVRAM = nullptr;
        m_vu0Code = nullptr;
        m_vu0Data = nullptr;
        m_vu1Code = nullptr;
        m_vu1Data = nullptr;
    };

    cleanup();
    m_seenGifCopy = false;
    m_dmaStartCount.store(0, std::memory_order_relaxed);
    m_gifCopyCount.store(0, std::memory_order_relaxed);
    m_gsWriteCount.store(0, std::memory_order_relaxed);
    m_vifWriteCount.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_completedDmacMutex);
        m_completedDmacCauses.clear();
    }
    m_codeRegions.clear();
    m_path3Masked = false;
    m_path3MaskedFifo.clear();
    m_vif1PendingPath2ImageQwc = 0u;
    m_vif1PendingPath2DirectHl = false;
    resetEeTimers();

    try
    {
        // Allocate main RAM
        m_rdram = new uint8_t[ramSize];
        std::memset(m_rdram, 0, ramSize);

        // Allocate scratchpad
        m_scratchpad = new uint8_t[PS2_SCRATCHPAD_SIZE];
        std::memset(m_scratchpad, 0, PS2_SCRATCHPAD_SIZE);
        ps2SetScratchpadHostPtr(m_scratchpad);

        // Initialize EE TLB entries (R5900 has 48 entries).
        m_tlbEntries.assign(48, TLBEntry{0, 0, 0, false});

        // Allocate IOP RAM
        iop_ram = new uint8_t[2 * 1024 * 1024]; // 2MB

        // Initialize IOP RAM with zeros
        std::memset(iop_ram, 0, 2 * 1024 * 1024);

        // Initialize I/O registers
        m_ioRegisters.clear();
        g_gifStatPtr = nullptr;
        g_gifStatMissSize = ~size_t(0);

        // Initialize GS registers
        memset(&gs_regs, 0, sizeof(gs_regs));
        // memset zero-fills std::atomic<uint64_t>::csr's bytes, which is not itself
        // a guaranteed-valid atomic store; make the zero-initialization explicit.
        gs_regs.csr.store(0);
        gs_regs.dispfb1 = (0ULL << 0) | (10ULL << 9) | (0ULL << 15) | (0ULL << 32) | (0ULL << 43);
        gs_regs.display1 = (0ULL << 0) | (0ULL << 12) | (0ULL << 23) | (0ULL << 27) | (639ULL << 32) | (447ULL << 44);
        gs_regs.dispfb2 = gs_regs.dispfb1;
        gs_regs.display2 = gs_regs.display1;
        g_histRegs = &gs_regs; // display registers for the F9 flip history

        // Allocate GS VRAM (4MB)
        m_gsVRAM = acquireExperimentalVram();
        if (!m_gsVRAM)
            m_gsVRAM = new uint8_t[PS2_GS_VRAM_SIZE];
        std::memset(m_gsVRAM, 0, PS2_GS_VRAM_SIZE);

        m_vu0Code = new uint8_t[PS2_VU0_CODE_SIZE];
        m_vu0Data = new uint8_t[PS2_VU0_DATA_SIZE];
        std::memset(m_vu0Code, 0, PS2_VU0_CODE_SIZE);
        std::memset(m_vu0Data, 0, PS2_VU0_DATA_SIZE);

        m_vu1Code = new uint8_t[PS2_VU1_CODE_SIZE];
        m_vu1Data = new uint8_t[PS2_VU1_DATA_SIZE];
        std::memset(m_vu1Code, 0, PS2_VU1_CODE_SIZE);
        std::memset(m_vu1Data, 0, PS2_VU1_DATA_SIZE);
        markVU0CodeModified();
        markVU1CodeModified();

        // Initialize VIF registers
        memset(&vif0_regs, 0, sizeof(vif0_regs));
        memset(&vif1_regs, 0, sizeof(vif1_regs));

        // Initialize DMA registers
        memset(dma_regs, 0, sizeof(dma_regs));

        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Error initializing PS2 memory: " << e.what() << std::endl;
        cleanup();
        return false;
    }
}

namespace
{
    // Real-time-paced EE Timer 0 (PS2X_EE_TIMER_REALTIME, on unless =0).
    // Shadow Hearts drives its ~1 kHz game clock (movement, effects, the battle judgement ring)
    // from Timer 0 interrupts, and uses it to keep motion at the right speed when frames drop.
    // Timer 0 counts emulated cycles, and the emulator often runs slower than the console
    // (15-40 of 60 vblanks per second), so that clock - and everything on it - slowed down too.
    // Timer 0 still advances only with emulated cycles (interrupts stay tied to emulated
    // execution; host-time interrupts starved the main thread), but each cycle counts k times,
    // where k = host time / emulated time over the last ~100 ms, clamped to [1, kRtMaxScale].
    // At full speed k = 1 and the timer is exact.
    constexpr uint64_t kRtWindowNs = 100000000u;   // re-measure the ratio every 100 ms of host time
    constexpr uint64_t kRtSampleCycles = 16384u;   // read the host clock at most this often
    constexpr uint64_t kRtMaxScale = 6u;
    constexpr uint64_t kRtOne = 256u;               // k in 1/256 units

    bool rtTimerEnabledRead()
    {
        static const bool on = []
        {
            const char *env = std::getenv("PS2X_EE_TIMER_REALTIME");
            const bool enabled = !(env && env[0] == '0');
            std::fprintf(stderr, "[ee-timer] Timer 0 %s (PS2X_EE_TIMER_REALTIME)" "\n",
                         enabled ? "paced to host time (up to 6x when the emulator runs slow)" : "counts emulated cycles only (old)");
            return enabled;
        }();
        return on;
    }

    uint64_t g_rtScale = kRtOne;
    uint64_t g_rtScaleRemainder = 0u;
    uint64_t g_rtPending = 0u;
    uint64_t g_rtWindowCycles = 0u;
    bool g_rtStarted = false;
    std::chrono::steady_clock::time_point g_rtWindowStart{};

    // claude-rtsmooth (see patch_rt.py): running-average shift (0 = each window as measured).
    uint32_t rtSmoothShift()
    {
        static const uint32_t shift = []
        {
            const char *v = std::getenv("PS2X_EE_TIMER_RT_SMOOTH");
            uint32_t s = (v && v[0]) ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : 2u;
            s = std::min<uint32_t>(s, 6u);
            if (s == 0u)
                std::fprintf(stderr, "[ee-timer] Timer 0 pacing follows each 100 ms window (PS2X_EE_TIMER_RT_SMOOTH=0)\n");
            else
                std::fprintf(stderr, "[ee-timer] Timer 0 pacing smoothed: 1/%u of each window's change\n", 1u << s);
            return s;
        }();
        return shift;
    }

    // Timer-0 cycles for eeCycles emulated cycles.
    uint64_t rtTimerCycles(uint64_t eeCycles)
    {
        g_rtWindowCycles += eeCycles;
        g_rtPending += eeCycles;
        if (g_rtPending >= kRtSampleCycles)
        {
            g_rtPending = 0u;
            const auto now = std::chrono::steady_clock::now();
            if (!g_rtStarted)
            {
                g_rtStarted = true;
                g_rtWindowStart = now;
                g_rtWindowCycles = 0u;
            }
            else
            {
                const uint64_t ns = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(now - g_rtWindowStart).count());
                if (ns >= kRtWindowNs)
                {
                    // host cycles = ns * 0.294912 (EE clock 294.912 MHz)
                    const uint64_t hostCycles = ns * 294912u / 1000000u;
                    uint64_t scale = g_rtWindowCycles ? hostCycles * kRtOne / g_rtWindowCycles : kRtOne;
                    scale = std::clamp<uint64_t>(scale, kRtOne, kRtMaxScale * kRtOne);
                    if (const uint32_t sh = rtSmoothShift(); sh != 0u)
                    {
                        const int64_t cur = static_cast<int64_t>(g_rtScale);
                        const int64_t step = (static_cast<int64_t>(scale) - cur) / (int64_t{1} << sh);
                        scale = static_cast<uint64_t>(std::clamp<int64_t>(cur + step, int64_t{kRtOne}, int64_t{kRtMaxScale * kRtOne}));
                    }
                    if (std::getenv("PS2X_EE_TIMER_DEBUG") && scale != g_rtScale)
                        std::fprintf(stderr, "[ee-timer] scale %.2f" "\n", static_cast<double>(scale) / kRtOne);
                    g_rtScale = scale;
                    g_rtWindowStart = now;
                    g_rtWindowCycles = 0u;
                }
            }
        }
        const uint64_t scaled = eeCycles * g_rtScale + g_rtScaleRemainder;
        g_rtScaleRemainder = scaled % kRtOne;
        return scaled / kRtOne;
    }

    // Speed (claude-eetimer): advanceEeTimers runs at every recompiled checkpoint (a few
    // dozen EE cycles), ~10% of the game thread in the field. With batching on, the cycles
    // are only accumulated until the next timer interrupt is due (the distance is computed
    // at each flush) or the game reads or writes a timer register, which flushes first, so
    // the game sees the same counts and interrupts are raised at the same checkpoint.
    // The GIF_STAT FQC clear keeps its old timing (the first advance after the set).
    // PS2X_EE_TIMER_BATCH=0 restores the per-checkpoint update.
    bool eeTimerBatchOnRead()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_EE_TIMER_BATCH");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[ee-timer] batching %s\n", enabled ? "on" : "off (PS2X_EE_TIMER_BATCH=0)");
            return enabled;
        }();
        return on;
    }
    constexpr uint64_t kEeTimerBatchCap = 1ull << 16; // flush at least this often
    uint64_t g_eeTimerPending = 0u;
    uint64_t g_eeTimerHorizon = 0u;      // flush when g_eeTimerPending reaches this
    uint64_t g_eeTimerRawHorizon = 0u;   // cyclesUntilNextEeTimerInterrupt at the last flush
    uint32_t g_eeTimerDeferredMask = 0u; // interrupts found by a flush outside advanceEeTimers
    bool g_eeTimerFlushing = false;
    bool g_gifFqcClearPending = false;

    // claude-eetimer2
    bool eeTimerFastOnRead()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_EE_TIMER_FAST");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[ee-timer] fast update %s\n", enabled ? "on" : "off (PS2X_EE_TIMER_FAST=0)");
            return enabled;
        }();
        return on;
    }
    // claude-heapfast: each switch read once (on first use, as before), then from a plain global.
    // -1 = not read yet, 0/1 = value, -2 = PS2X_EE_TIMER_FLAG_CACHE=0 (ask the function every time).
    int8_t g_rtTimerCache = -1, g_eeTimerBatchCache = -1, g_eeTimerFastCache = -1;
    inline bool cachedFlag(int8_t &cache, bool (*read)())
    {
        const int8_t c = cache;
        if (c >= 0)
            return c != 0;
        if (c == -1)
        {
            const char *v = std::getenv("PS2X_EE_TIMER_FLAG_CACHE");
            if (v && v[0] == '0')
            {
                cache = -2;
                return read();
            }
            const bool value = read();
            cache = value ? 1 : 0;
            return value;
        }
        return read();
    }
    inline bool rtTimerEnabled() { return cachedFlag(g_rtTimerCache, rtTimerEnabledRead); }
    inline bool eeTimerBatchOn() { return cachedFlag(g_eeTimerBatchCache, eeTimerBatchOnRead); }
    inline bool eeTimerFastOn() { return cachedFlag(g_eeTimerFastCache, eeTimerFastOnRead); }
}

// Applies the accumulated cycles and works out the next flush point.
static uint32_t eeTimerFlush(PS2Memory &mem) noexcept
{
    const uint64_t cycles = g_eeTimerPending;
    g_eeTimerPending = 0u;
    g_eeTimerFlushing = true;
    const uint32_t mask = cycles ? mem.advanceEeTimers(cycles) : 0u;
    g_eeTimerRawHorizon = mem.cyclesUntilNextEeTimerInterrupt();
    g_eeTimerFlushing = false;
    g_eeTimerHorizon = std::min(g_eeTimerRawHorizon, kEeTimerBatchCap);
    return mask;
}

void PS2Memory::resetEeTimers() noexcept
{
    m_eeTimers = {};
    g_rtScale = kRtOne;
    g_rtScaleRemainder = 0u;
    g_rtPending = 0u;
    g_rtWindowCycles = 0u;
    g_rtStarted = false;
    g_eeTimerPending = 0u;
    g_eeTimerHorizon = 0u;
    g_eeTimerRawHorizon = 0u;
    g_eeTimerDeferredMask = 0u;
    // The EE kernel keeps Timer 3 running as a free-running H-BLANK counter (its alarm time
    // base). Games read T3_COUNT directly as a clock without configuring it, so start it the
    // way the BIOS leaves it: count enabled (CUE), clock = H-BLANK (CLKS=3), no interrupts.
    m_eeTimers[3].mode = (1u << 7) | 3u;
}

// claude-gamefast: batching on, nothing pending and no timer due = only add the cycles; all else as before.
uint32_t PS2Memory::advanceEeTimers(uint64_t eeCycles) noexcept
{
    const uint64_t pending = g_eeTimerPending + eeCycles;
    if (g_eeTimerBatchCache == 1 && eeCycles != 0u && !g_eeTimerFlushing && !g_gifFqcClearPending && g_eeTimerDeferredMask == 0u &&
        pending < g_eeTimerHorizon)
    {
        g_eeTimerPending = pending;
        return 0u;
    }
    return advanceEeTimersSlow(eeCycles);
}

uint32_t PS2Memory::advanceEeTimersSlow(uint64_t eeCycles) noexcept
{
    if (eeCycles == 0u)
    {
        return 0u;
    }

    constexpr uint32_t kGifStat = 0x10003020u;
    constexpr uint32_t kGifFqcMask = 0x1F000000u;
    if (eeTimerBatchOn() && !g_eeTimerFlushing)
    {
        if (g_gifFqcClearPending)
        {
            g_gifFqcClearPending = false;
            auto it = m_ioRegisters.find(kGifStat);
            if (it != m_ioRegisters.end())
                it->second &= ~kGifFqcMask;
        }
        g_eeTimerPending += eeCycles;
        uint32_t mask = g_eeTimerDeferredMask;
        g_eeTimerDeferredMask = 0u;
        if (g_eeTimerPending >= g_eeTimerHorizon)
            mask |= eeTimerFlush(*this);
        return mask;
    }
    const bool fast = eeTimerFastOn();
    if (!g_eeTimerFlushing)
    {
        if (fast)
        {
            if (g_gifStatPtr == nullptr && m_ioRegisters.size() != g_gifStatMissSize)
            {
                auto gifStatIt = m_ioRegisters.find(kGifStat);
                if (gifStatIt != m_ioRegisters.end())
                    g_gifStatPtr = &gifStatIt->second;
                else
                    g_gifStatMissSize = m_ioRegisters.size();
            }
            if (g_gifStatPtr != nullptr && (*g_gifStatPtr & kGifFqcMask) != 0u)
                *g_gifStatPtr &= ~kGifFqcMask;
        }
        else
        {
            auto gifStatIt = m_ioRegisters.find(kGifStat);
            if (gifStatIt != m_ioRegisters.end())
                gifStatIt->second &= ~kGifFqcMask;
        }
    }

    uint32_t interruptMask = 0u;
    const bool realtime = rtTimerEnabled();
    const uint64_t rtCycles = realtime ? rtTimerCycles(eeCycles) : 0u;
    for (size_t index = 0; index < m_eeTimers.size(); ++index)
    {
        EeTimer &timer = m_eeTimers[index];
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint64_t timerCycles = (realtime && index == 0u) ? rtCycles : eeCycles;
        const uint32_t clks = timer.mode & kEeTimerModeClksMask;
        const uint64_t clockHz = kEeTimerClockHz[clks];
        uint64_t ticks;
        // clockHz = kEeClockHz >> shift; clockRemainder is k * clockHz with k < 2^shift (it only
        // ever becomes 0 or (x * clockHz) % kEeClockHz); anything else takes the old path.
        uint64_t carried = 0u;
        switch (clks)
        {
        case 0u: carried = timer.clockRemainder / kEeTimerClockHz[0]; break;
        case 1u: carried = timer.clockRemainder / kEeTimerClockHz[1]; break;
        case 2u: carried = timer.clockRemainder / kEeTimerClockHz[2]; break;
        default: break;
        }
        if (fast && clks != 3u && carried * clockHz == timer.clockRemainder)
        {
            const uint32_t shift = clks == 0u ? 1u : (clks == 1u ? 5u : 9u);
            const uint64_t total = timerCycles + carried;
            ticks = total >> shift;
            timer.clockRemainder = (total & ((1ull << shift) - 1u)) * clockHz;
        }
        else
        {
            const uint64_t wholeSeconds = timerCycles / kEeClockHz;
            const uint64_t remainingCycles = timerCycles % kEeClockHz;
            const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
            ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
            timer.clockRemainder = scaled % kEeClockHz;
        }
        if (ticks == 0u)
        {
            continue;
        }

        const uint32_t oldCount = timer.count & 0xFFFFu;
        const uint32_t compare = timer.compare & 0xFFFFu;
        const uint64_t compareDistance = ticksUntilMatch(oldCount, compare);
        const uint64_t overflowDistance = 0x10000ull - oldCount;
        const bool zeroReturn = (timer.mode & kEeTimerModeZret) != 0u;
        const bool compareReached = ticks >= compareDistance;
        bool overflowReached = false;

        if (zeroReturn)
        {
            overflowReached = ticks >= overflowDistance && overflowDistance <= compareDistance;
            if (compareReached)
            {
                const uint64_t remaining = ticks - compareDistance;
                timer.count = compare == 0u
                                  ? static_cast<uint32_t>(remaining & 0xFFFFu)
                                  : static_cast<uint32_t>(remaining % compare);
            }
            else
            {
                timer.count = static_cast<uint32_t>((oldCount + ticks) & 0xFFFFu);
            }
        }
        else
        {
            overflowReached = ticks >= overflowDistance;
            timer.count = static_cast<uint32_t>((oldCount + ticks) & 0xFFFFu);
        }

        if (compareReached && (timer.mode & kEeTimerModeCmpe) != 0u && (timer.mode & kEeTimerModeEquf) == 0u)
        {
            timer.mode |= kEeTimerModeEquf;
            interruptMask |= 1u << index;
        }
        if (overflowReached && (timer.mode & kEeTimerModeOvfe) != 0u && (timer.mode & kEeTimerModeOvff) == 0u)
        {
            timer.mode |= kEeTimerModeOvff;
            interruptMask |= 1u << index;
        }
    }
    return interruptMask;
}

uint64_t PS2Memory::cyclesUntilNextEeTimerInterrupt() const noexcept
{
    uint64_t nearest = std::numeric_limits<uint64_t>::max();
    for (const EeTimer &timer : m_eeTimers)
    {
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint32_t count = timer.count & 0xFFFFu;
        const uint32_t compare = timer.compare & 0xFFFFu;
        const uint64_t compareDistance = ticksUntilMatch(count, compare);
        const uint64_t overflowDistance = 0x10000ull - count;
        uint64_t eventTicks = std::numeric_limits<uint64_t>::max();

        if ((timer.mode & kEeTimerModeCmpe) != 0u &&
            (timer.mode & kEeTimerModeEquf) == 0u)
        {
            eventTicks = compareDistance;
        }
        const bool overflowCanOccur = (timer.mode & kEeTimerModeZret) == 0u ||
                                      overflowDistance <= compareDistance;
        if (overflowCanOccur &&
            (timer.mode & kEeTimerModeOvfe) != 0u &&
            (timer.mode & kEeTimerModeOvff) == 0u)
        {
            eventTicks = std::min(eventTicks, overflowDistance);
        }
        if (eventTicks == std::numeric_limits<uint64_t>::max())
        {
            continue;
        }

        const uint64_t clockHz = kEeTimerClockHz[timer.mode & kEeTimerModeClksMask];
        const uint64_t numerator = eventTicks * kEeClockHz - timer.clockRemainder;
        uint64_t cycles = (numerator + clockHz - 1u) / clockHz;
        if (&timer == &m_eeTimers[0] && rtTimerEnabled())
            cycles = (cycles * kRtOne + g_rtScale - 1u) / g_rtScale;
        nearest = std::min(nearest, std::max<uint64_t>(1u, cycles));
    }
    // Batching: the timers still stand where the last flush left them.
    if (nearest != std::numeric_limits<uint64_t>::max() && eeTimerBatchOn() && !g_eeTimerFlushing)
        nearest = nearest > g_eeTimerPending ? nearest - g_eeTimerPending : 1u;
    return nearest;
}

bool PS2Memory::isScratchpad(uint32_t address) const
{
    return ps2IsScratchpadAddress(address);
}

uint8_t *PS2Memory::mapVuMemory(uint32_t physAddr, uint32_t size, uint32_t &offset, uint32_t &limit)
{
    return const_cast<uint8_t *>(static_cast<const PS2Memory *>(this)->mapVuMemory(physAddr, size, offset, limit));
}

const uint8_t *PS2Memory::mapVuMemory(uint32_t physAddr, uint32_t size, uint32_t &offset, uint32_t &limit) const
{
    if (mtvuMustSync())
    {
        if (isVu1Address(physAddr))
            Mtvu::get().sync(kMtvuVu1Mem);
        else if (g_mtvuStrict)
            Mtvu::get().sync(kMtvuStrict);
    }
    auto mapRange = [&](uint32_t base, uint32_t rangeSize, const uint8_t *ptr) -> const uint8_t *
    {
        if (!ptr || physAddr < base)
        {
            return nullptr;
        }
        const uint32_t local = physAddr - base;
        if (local >= rangeSize || size > (rangeSize - local))
        {
            return nullptr;
        }
        offset = local;
        limit = rangeSize;
        return ptr;
    };

    if (const uint8_t *ptr = mapRange(PS2_VU0_CODE_BASE, PS2_VU0_CODE_SIZE, m_vu0Code))
    {
        return ptr;
    }
    if (const uint8_t *ptr = mapRange(PS2_VU0_DATA_BASE, PS2_VU0_DATA_SIZE, m_vu0Data))
    {
        return ptr;
    }
    if (const uint8_t *ptr = mapRange(PS2_VU1_CODE_BASE, PS2_VU1_CODE_SIZE, m_vu1Code))
    {
        return ptr;
    }
    return mapRange(PS2_VU1_DATA_BASE, PS2_VU1_DATA_SIZE, m_vu1Data);
}

uint32_t PS2Memory::translateAddress(uint32_t virtualAddress)
{
    if (isScratchpad(virtualAddress))
    {
        return ps2ScratchpadOffset(virtualAddress);
    }

    // EE uncached aliases of main RAM (per PS2 memory map):
    //   0x20000000-0x3FFFFFFF -> 32MB mirror of RDRAM
    // This includes the accelerated window rooted at 0x30100000.
    if (Ps2IsUncachedRamMirrorAddress(virtualAddress))
    {
        return virtualAddress & PS2_RAM_MASK;
    }

    // KSEG0/KSEG1 direct-mapped window.
    if (Ps2IsKseg01Address(virtualAddress))
    {
        return Ps2DirectMappedPhysicalAddress(virtualAddress);
    }

    // In this runtime, low segments are treated as physical-style addresses already.
    if (virtualAddress < 0x80000000)
    {
        return virtualAddress;
    }

    // KSEG2/KSEG3 are TLB mapped.
    if (Ps2IsKseg23Address(virtualAddress))
    {
        for (const auto &entry : m_tlbEntries)
        {
            if (entry.valid)
            {
                // PageMask uses bits [24:13]. Build an address-level mask (plus 4KB base page bits).
                const uint32_t mask = entry.mask & 0x01FFE000u;
                const uint32_t compareMask = ~(mask | 0xFFFu);
                if ((virtualAddress & compareMask) == (entry.vpn & compareMask))
                {
                    // TLB hit
                    const uint32_t pageOffsetMask = mask | 0xFFFu;
                    const uint32_t physBase = entry.pfn << 12;
                    return physBase | (virtualAddress & pageOffsetMask);
                }
            }
        }
        throw std::runtime_error("TLB miss for address: 0x" + std::to_string(virtualAddress));
    }

    return virtualAddress;
}

bool PS2Memory::tlbRead(uint32_t index, uint32_t &vpn, uint32_t &pfn, uint32_t &mask, bool &valid) const
{
    if (index >= m_tlbEntries.size())
    {
        return false;
    }

    const TLBEntry &entry = m_tlbEntries[index];
    vpn = entry.vpn;
    pfn = entry.pfn;
    mask = entry.mask;
    valid = entry.valid;
    return true;
}

bool PS2Memory::tlbWrite(uint32_t index, uint32_t vpn, uint32_t pfn, uint32_t mask, bool valid)
{
    if (index >= m_tlbEntries.size())
    {
        return false;
    }

    TLBEntry &entry = m_tlbEntries[index];
    entry.vpn = vpn & 0xFFFFF000u;
    entry.pfn = pfn & 0x000FFFFFu;
    entry.mask = mask & 0x01FFE000u;
    entry.valid = valid;
    return true;
}

int32_t PS2Memory::tlbProbe(uint32_t vpn) const
{
    const uint32_t normalizedVpn = vpn & 0xFFFFF000u;
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_tlbEntries.size()); ++i)
    {
        const TLBEntry &entry = m_tlbEntries[i];
        if (!entry.valid)
        {
            continue;
        }

        const uint32_t mask = entry.mask & 0x01FFE000u;
        const uint32_t compareMask = ~(mask | 0xFFFu);
        if ((normalizedVpn & compareMask) == (entry.vpn & compareMask))
        {
            return static_cast<int32_t>(i);
        }
    }

    return -1;
}

uint8_t PS2Memory::read8(uint32_t address)
{
    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return m_scratchpad[physAddr];
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return m_rdram[physAddr];
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint8_t), vuOffset, vuLimit))
    {
        (void)vuLimit;
        return vuMem[vuOffset];
    }
    else if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t value = readIORegister(regAddr);
        uint32_t shift = (physAddr & 3) * 8;
        return static_cast<uint8_t>((value >> shift) & 0xFF);
    }

    return 0;
}

uint16_t PS2Memory::read16(uint32_t address)
{
    if (address & 1)
    {
        throw std::runtime_error("Unaligned 16-bit read at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint16_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read16 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint16_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read16 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint16_t), vuOffset, vuLimit))
    {
        return loadScalar<uint16_t>(vuMem, vuOffset, vuLimit, "read16 vu", address);
    }
    else if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t value = readIORegister(regAddr);
        uint32_t shift = (physAddr & 2) * 8;
        return static_cast<uint16_t>((value >> shift) & 0xFFFF);
    }

    return 0;
}

uint32_t PS2Memory::read32(uint32_t address)
{
    if (address & 3)
    {
        throw std::runtime_error("Unaligned 32-bit read at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        uint32_t off = address & 7;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (mtvuMustSync() && ((regOff >= 0x1000u && regOff != kGsCsrRegOffset) || g_mtvuStrict))
            Mtvu::get().sync(regOff == kGsCsrRegOffset ? kMtvuStrict : kMtvuGsPrivRead);
        if (regOff == kGsCsrRegOffset)
        {
            uint64_t val = gsCsrRead(gs_regs.csr.load());
            return (uint32_t)(val >> (off * 8));
        }
        uint64_t *reg = gsRegPtr(gs_regs, address);
        if (!reg)
            return 0;
        uint64_t val = *reg;
        return (uint32_t)(val >> (off * 8));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint32_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read32 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint32_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read32 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint32_t), vuOffset, vuLimit))
    {
        return loadScalar<uint32_t>(vuMem, vuOffset, vuLimit, "read32 vu", address);
    }
    else if (isIoRegister(physAddr))
    {
        return readIORegister(physAddr);
    }

    return 0;
}

uint64_t PS2Memory::read64(uint32_t address)
{
    if (address & 7)
    {
        throw std::runtime_error("Unaligned 64-bit read at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (mtvuMustSync() && ((regOff >= 0x1000u && regOff != kGsCsrRegOffset) || g_mtvuStrict))
            Mtvu::get().sync(regOff == kGsCsrRegOffset ? kMtvuStrict : kMtvuGsPrivRead);
        if (regOff == kGsCsrRegOffset)
        {
            return gsCsrRead(gs_regs.csr.load());
        }
        uint64_t *reg = gsRegPtr(gs_regs, address);
        return reg ? *reg : 0;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint64_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read64 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint64_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read64 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint64_t), vuOffset, vuLimit))
    {
        return loadScalar<uint64_t>(vuMem, vuOffset, vuLimit, "read64 vu", address);
    }

    // 64-bit IO read: compose from the two adjacent 32-bit IO register slots
    // to avoid any side-effects from read32 handlers.
    if (isIoRegister(address))
    {
        if (g_mtvuStrict)
            mtvuSync(kMtvuStrict);
        uint32_t lo = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        uint32_t hi = m_ioRegisters.count(address + 4) ? m_ioRegisters[address + 4] : 0u;
        return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
    }
    return (uint64_t)read32(address) | ((uint64_t)read32(address + 4) << 32);
}

__m128i PS2Memory::read128(uint32_t address)
{
    if (address & 15)
    {
        throw std::runtime_error("Unaligned 128-bit read at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        inRange(physAddr, sizeof(__m128i), PS2_SCRATCHPAD_SIZE, "read128 scratchpad", address);
        return _mm_loadu_si128(reinterpret_cast<__m128i *>(&m_scratchpad[physAddr]));
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        inRange(physAddr, sizeof(__m128i), PS2_RAM_SIZE, "read128 rdram", address);
        return _mm_loadu_si128(reinterpret_cast<__m128i *>(&m_rdram[physAddr]));
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(__m128i), vuOffset, vuLimit))
    {
        inRange(vuOffset, sizeof(__m128i), vuLimit, "read128 vu", address);
        return _mm_loadu_si128(reinterpret_cast<const __m128i *>(vuMem + vuOffset));
    }

    // 128-bit reads are primarily for quad-word loads in the EE, which are only valid for RAM areas
    // Return zeroes for unsupported areas
    return _mm_setzero_si128();
}

void PS2Memory::write8(uint32_t address, uint8_t value)
{
    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        m_scratchpad[physAddr] = value;
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        m_rdram[physAddr] = value;
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint8_t), vuOffset, vuLimit))
        {
            (void)vuLimit;
            vuMem[vuOffset] = value;
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        // IO registers - handle byte writes by modifying the appropriate byte in the word
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t shift = (physAddr & 3) * 8;
        uint32_t mask = ~(0xFF << shift);
        uint32_t newValue = (m_ioRegisters[regAddr] & mask) | ((uint32_t)value << shift);
        writeIORegister(regAddr, newValue);
    }
}

void PS2Memory::write16(uint32_t address, uint16_t value)
{
    if (address & 1)
    {
        throw std::runtime_error("Unaligned 16-bit write at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint16_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write16 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        storeScalar<uint16_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write16 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint16_t), vuOffset, vuLimit))
        {
            storeScalar<uint16_t>(vuMem, vuOffset, vuLimit, value, "write16 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t shift = (physAddr & 2) * 8;
        uint32_t mask = ~(0xFFFF << shift);
        uint32_t newValue = (m_ioRegisters[regAddr] & mask) | ((uint32_t)value << shift);
        writeIORegister(regAddr, newValue);
    }
}

void PS2Memory::write32(uint32_t address, uint32_t value)
{
    if (address & 3)
    {
        throw std::runtime_error("Unaligned 32-bit write at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        uint32_t off = address & 7;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (gsPrivWriteNeedsSync(regOff, off, value) || g_mtvuStrict)
            mtvuSync(kMtvuGsPrivWrite);
        if (regOff == kGsCsrRegOffset)
        {
            // CSR: bits 0..1 of the low dword are write-one-to-clear status bits.
            // Done as a single atomic RMW -- see writeCsrHalf's comment.
            writeCsrHalf(gs_regs.csr, off, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            uint64_t mask = 0xFFFFFFFFULL << (off * 8);
            uint64_t newVal = (*reg & ~mask) | ((uint64_t)value << (off * 8));
            *reg = newVal;
        }
        return;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint32_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write32 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        // Check if this might be code modification
        markModified(address, 4);

        storeScalar<uint32_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write32 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint32_t), vuOffset, vuLimit))
        {
            storeScalar<uint32_t>(vuMem, vuOffset, vuLimit, value, "write32 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        writeIORegister(physAddr, value);
    }
}

void PS2Memory::write64(uint32_t address, uint64_t value)
{
    if (address & 7)
    {
        throw std::runtime_error("Unaligned 64-bit write at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (gsPrivWriteNeedsSync(regOff, 0u, value) || g_mtvuStrict)
            mtvuSync(kMtvuGsPrivWrite);
        if (regOff == kGsCsrRegOffset)
        {
            // CSR: bits 0..1 are write-one-to-clear status bits. Done as a single
            // atomic RMW -- see writeCsrFull's comment.
            writeCsrFull(gs_regs.csr, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            *reg = value;
        }
        return;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint64_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write64 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        markModified(address, 8);
        storeScalar<uint64_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write64 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint64_t), vuOffset, vuLimit))
        {
            storeScalar<uint64_t>(vuMem, vuOffset, vuLimit, value, "write64 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        write32(address, (uint32_t)value);
        write32(address + 4, (uint32_t)(value >> 32));
    }
}

void PS2Memory::write128(uint32_t address, __m128i value)
{
    if (address & 15)
    {
        throw std::runtime_error("Unaligned 128-bit write at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (!scratch && physAddr == 0x10004000u) // VIF0_FIFO
    {
        alignas(16) uint8_t fifoData[16];
        _mm_storeu_si128(reinterpret_cast<__m128i *>(fifoData), value);
        processVIF0Data(fifoData, sizeof(fifoData));
        return;
    }
    if (!scratch && physAddr == 0x10005000u) // VIF1_FIFO
    {
        alignas(16) uint8_t fifoData[16];
        _mm_storeu_si128(reinterpret_cast<__m128i *>(fifoData), value);
        if (mtvuSubmitEnabled())
        {
            Mtvu::get().ensureStarted(this);
            MtvuJob job;
            job.addCopy(MtvuOp::Vif1, fifoData, sizeof(fifoData));
            Mtvu::get().submit(std::move(job));
            return;
        }
        processVIF1Data(fifoData, sizeof(fifoData));
        return;
    }

    if (scratch)
    {
        inRange(physAddr, sizeof(__m128i), PS2_SCRATCHPAD_SIZE, "write128 scratchpad", address);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_scratchpad[physAddr]), value);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        markModified(address, 16);
        inRange(physAddr, sizeof(__m128i), PS2_RAM_SIZE, "write128 rdram", address);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_rdram[physAddr]), value);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(__m128i), vuOffset, vuLimit))
        {
            inRange(vuOffset, sizeof(__m128i), vuLimit, "write128 vu", address);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(vuMem + vuOffset), value);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        // Non-RAM 128-bit stores are modeled as two 64-bit stores.
        uint64_t lo = _mm_extract_epi64(value, 0);
        uint64_t hi = _mm_extract_epi64(value, 1);

        write64(address, lo);
        write64(address + 8, hi);
    }
}

// claude-dmarun: see patch_dmarun.py.
static int dmaRunModeRead()
{
    const char *v = std::getenv("PS2X_DMA_RUN");
    const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
    std::fprintf(stderr, "[dma-run] chain DMA copies contiguous pieces in one go: %s (PS2X_DMA_RUN=%d)\n",
                 m == 0 ? "off" : (m == 2 ? "on, checked against piece by piece" : "on"), m);
    return m;
}
static const int g_dmaRunMode = dmaRunModeRead();
static uint64_t g_dmaRunChains = 0, g_dmaRunPieces = 0, g_dmaRunCopies = 0, g_dmaRunBytes = 0, g_dmaRunBad = 0;

bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)
{
    if (mtvuMustSync())
    {
        // VIF1 registers change vif1_regs / the PATH3 mask, GIF registers the GIF state,
        // and the GS IMR/CSR/BUSDIR/SIGLBLID bank is shared with the GS frontend.
        if (address >= 0x10003C00u && address < 0x10003E00u)
            Mtvu::get().sync(kMtvuVifReg);
        else if (address >= 0x10003000u && address < 0x10003100u)
            Mtvu::get().sync(kMtvuGifReg);
        else if (isGsPrivReg(address) &&
                 gsPrivWriteNeedsSync((address - PS2_GS_PRIV_REG_BASE) & ~0x7u, address & 7u, value))
            Mtvu::get().sync(kMtvuGsPrivWrite);
        else if (g_mtvuStrict)
            Mtvu::get().sync(kMtvuStrict);
    }
    size_t timerIndex = 0u;
    uint32_t timerOffset = 0u;
    if (decodeEeTimerRegister(address, timerIndex, timerOffset))
    {
        if (eeTimerBatchOn())
        {
            g_eeTimerDeferredMask |= eeTimerFlush(*this);
            g_eeTimerHorizon = 0u; // recompute the next flush point after this write
        }
        EeTimer &timer = m_eeTimers[timerIndex];
        switch (timerOffset)
        {
        case kEeTimerCountOffset:
            timer.count = value & 0xFFFFu;
            timer.clockRemainder = 0u;
            break;
        case kEeTimerModeOffset:
        {
            const uint32_t previousMode = timer.mode;
            const uint32_t status = (previousMode & kEeTimerModeStatusMask) & ~(value & kEeTimerModeStatusMask);
            timer.mode = (value & kEeTimerModeConfigMask) | status;
            if (((previousMode ^ timer.mode) & (kEeTimerModeClksMask | kEeTimerModeCue)) != 0u)
            {
                timer.clockRemainder = 0u;
            }
            break;
        }
        case kEeTimerCompareOffset:
            timer.compare = value & 0xFFFFu;
            break;
        case kEeTimerHoldOffset:
            timer.hold = value & 0xFFFFu;
            break;
        default:
            return false;
        }
        return true;
    }

    if (isGsPrivReg(address))
    {
        // NB: unreachable from write8/16/32/64 today since those all funnel IO
        // register writes through addresses in PS2_IO_BASE's range, which is
        // disjoint from PS2_GS_PRIV_REG_BASE; kept correct for direct callers.
        m_ioRegisters[address] = value;
        const uint32_t off = address & 7u;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            writeCsrHalf(gs_regs.csr, off, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            const uint64_t mask = 0xFFFFFFFFull << (off * 8u);
            *reg = (*reg & ~mask) | (static_cast<uint64_t>(value) << (off * 8u));
        }
        m_gsWriteCount.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    if (address >= 0x10002000 && address <= 0x10002030)
    {
        if (address == 0x10002010)
        {
            m_ioRegisters[address] = value & ~(1u << 31);
            if (value & (1u << 30))
            {
                m_ioRegisters[0x10002000] = 0;
                m_ioRegisters[0x10002020] = 0;
                m_ioRegisters[0x10002030] = 0;
            }
        }
        else
        {
            m_ioRegisters[address] = value;
        }
        return true;
    }

    if (address == 0x1000E010u)
    {
        const uint32_t current = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        uint32_t status = current & 0x3FFu;
        uint32_t mask = (current >> 16) & 0x3FFu;

        // D_STAT low bits are W1C status, high bits [16..25] toggle masks on write-one.
        status &= ~(value & 0x3FFu);
        mask ^= ((value >> 16) & 0x3FFu);

        uint32_t next = (current & ~((0x3FFu) | (0x3FFu << 16) | (1u << 31)));
        next |= status | (mask << 16);
        if ((status & mask) != 0u)
            next |= (1u << 31);
        m_ioRegisters[address] = next;
        return true;
    }

    m_ioRegisters[address] = value;

    if (address >= 0x10003C00u && address < 0x10003E00u)
    {
        m_vifWriteCount.fetch_add(1, std::memory_order_relaxed);

        switch (address)
        {
        case 0x10003C10u:     // VIF1_FBRST
            if (value & 0x1u) // RST
            {
                const bool wasPath3Masked = m_path3Masked;
                std::memset(&vif1_regs, 0, sizeof(vif1_regs));
                m_vif1PendingPath2ImageQwc = 0u;
                m_vif1PendingPath2DirectHl = false;
                m_path3Masked = false;
                if (wasPath3Masked)
                    flushMaskedPath3Packets();
            }
            if (value & 0x8u) // STC
            {
                vif1_regs.stat &= ~((1u << 8) | (1u << 9) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 13));
            }
            break;
        case 0x10003C30u:
            vif1_regs.mark = value & 0xFFFFu;
            vif1_regs.stat &= ~(1u << 6); // clear MRK flag on CPU write
            break;
        case 0x10003C40u:
            vif1_regs.cycle = value & 0xFFFFu;
            break;
        case 0x10003C50u:
            vif1_regs.mode = value & 0x3u;
            break;
        case 0x10003C60u:
            vif1_regs.num = value & 0xFFu;
            break;
        case 0x10003C70u:
            vif1_regs.mask = value;
            break;
        case 0x10003C80u:
            vif1_regs.code = value;
            break;
        case 0x10003C90u:
            vif1_regs.itops = value & 0x3FFu;
            break;
        case 0x10003CA0u:
            vif1_regs.base = value & 0x3FFu;
            break;
        case 0x10003CB0u:
            vif1_regs.ofst = value & 0x3FFu;
            break;
        case 0x10003CC0u:
            vif1_regs.tops = value & 0x3FFu;
            break;
        case 0x10003CD0u:
            vif1_regs.itop = value & 0x3FFu;
            break;
        case 0x10003CE0u:
            vif1_regs.top = value & 0x3FFu;
            break;
        default:
            break;
        }

        return true;
    }

    if (address >= 0x10003800u && address < 0x10003A00u)
    {
        m_vifWriteCount.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    if (address >= 0x10008000 && address < 0x1000F000)
    {
        if ((address & 0xFF) == 0x00 && (value & 0x100))
        {
            const auto dctrlIt = m_ioRegisters.find(0x1000E000u);
            const bool dmacEnabled = (dctrlIt == m_ioRegisters.end()) || ((dctrlIt->second & 0x1u) != 0u);
            if (!dmacEnabled)
            {
                return true;
            }

            const uint32_t channelBase = address & 0xFFFFFF00;
            const uint32_t madr = m_ioRegisters[channelBase + 0x10];
            const uint32_t qwc = m_ioRegisters[channelBase + 0x20];
            m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);

            if (tryProcessScratchpadDma(channelBase, value))
            {
                return true;
            }

            if ((channelBase == 0x1000A000u || channelBase == 0x10009000u || channelBase == 0x10008000u) && (m_gsVRAM || channelBase == 0x10008000u))
            {
                // DMAC addresses use bit 31 for scratchpad selection. Keep that
                // encoding in the channel registers and translate it for memory access.
                const auto dmaSourceAddress = [](uint32_t addr)
                {
                    return (addr & 0x80000000u) != 0u
                               ? PS2_SCRATCHPAD_BASE + (addr & (PS2_SCRATCHPAD_SIZE - 1u))
                               : addr;
                };
                const auto advanceDmaAddress = [&](uint32_t addr, uint32_t bytes)
                {
                    if ((addr & 0x80000000u) != 0u)
                        return 0x80000000u | ((addr + bytes) & (PS2_SCRATCHPAD_SIZE - 1u));
                    if (isScratchpad(addr))
                        return PS2_SCRATCHPAD_BASE + ((addr + bytes) & (PS2_SCRATCHPAD_SIZE - 1u));
                    return addr + bytes;
                };
                auto enqueueTransfer = [&](uint32_t srcAddr, uint32_t qwCount)
                {
                    if (qwCount == 0)
                        return;
                    srcAddr = dmaSourceAddress(srcAddr);
                    const bool scratch = isScratchpad(srcAddr);
                    PendingTransfer pt;
                    pt.fromScratchpad = scratch;
                    pt.srcAddr = srcAddr;
                    pt.qwc = qwCount;
                    if (channelBase == 0x1000A000u)
                        m_pendingGifTransfers.push_back(pt);
                    else if (channelBase == 0x10009000u)
                        m_pendingVif1Transfers.push_back(pt);
                    else if (channelBase == 0x10008000u)
                        m_pendingVif0Transfers.push_back(pt);
                };

                uint32_t chcr = value;
                uint32_t mode = (chcr >> 2) & 0x3;

                if (mode == 0 && qwc > 0)
                {
                    enqueueTransfer(madr, qwc);
                }
                else if (mode == 1)
                {
                    uint32_t tagAddr = m_ioRegisters[channelBase + 0x30];
                    uint32_t asr0 = m_ioRegisters[channelBase + 0x40];
                    uint32_t asr1 = m_ioRegisters[channelBase + 0x50];
                    uint32_t asp = (chcr >> 4) & 0x3u;
                    const bool tieEnabled = (chcr & (1u << 7)) != 0u;
                    // Real DMA has no tag limit; this only guards against a looping chain. 4096 was too
                    // low: Shadow Hearts' field packets use ~4100 tags per frame and the tail (room
                    // objects, the final STCYCL 1/1) was silently dropped, so objects blinked.
                    const int kMaxChainTags = 1 << 20;
                    std::vector<uint8_t> chainBuf;
                    const int poolChannel = channelBase == 0x1000A000u ? 0 : channelBase == 0x10009000u ? 1 : -1;
                    const bool pooled = poolChannel >= 0 && g_mtvuStarted.load(std::memory_order_acquire) && DmaBufPool::enabled();
                    if (pooled)
                    {
                        const uint64_t last = dmaPool().lastSize[poolChannel].load(std::memory_order_relaxed);
                        chainBuf = dmaPool().take(static_cast<size_t>(last + last / 8u + 4096u));
                    }
                    static const bool lateFillDiag = std::getenv("PS2X_FRAMESTATS") != nullptr;
                    if (lateFillDiag && channelBase == 0x10009000u && !g_ps2xZeroRefs.empty())
                    {
                        for (const Ps2xZeroRef &z : g_ps2xZeroRefs)
                        {
                            const uint32_t phys = z.addr & PS2_RAM_MASK;
                            if (phys + z.qwc * 16u <= PS2_RAM_SIZE && !ps2xAllZero(m_rdram + phys, z.qwc * 16u) &&
                                g_ps2xLateFillLogs < 400u)
                            {
                                ++g_ps2xLateFillLogs;
                                std::fprintf(stderr, "[dma:late-fill] frame=%u data=%08x qwc=%u was all zero when the DMA started, filled afterwards\n",
                                             z.frame, z.addr, z.qwc);
                            }
                        }
                        g_ps2xZeroRefs.clear();
                    }

                    // claude-dmarun: pieces collect into a pending run, copied when a gap comes.
                    const int runMode = g_dmaRunMode;
                    uintptr_t runStart = 0u;
                    size_t runBytes = 0u;
                    std::vector<uint8_t> chainOld; // check mode: built piece by piece
                    auto flushRun = [&]()
                    {
                        if (runBytes != 0u)
                        {
                            const uint8_t *p = reinterpret_cast<const uint8_t *>(runStart);
                            chainBuf.insert(chainBuf.end(), p, p + runBytes);
                            ++g_dmaRunCopies;
                            runBytes = 0u;
                        }
                    };
                    auto dmaAppend = [&](const uint8_t *p, size_t n)
                    {
                        if (runMode == 0)
                        {
                            chainBuf.insert(chainBuf.end(), p, p + n);
                            return;
                        }
                        ++g_dmaRunPieces;
                        g_dmaRunBytes += n;
                        if (runMode == 2)
                            chainOld.insert(chainOld.end(), p, p + n);
                        const uintptr_t at = reinterpret_cast<uintptr_t>(p);
                        if (runBytes != 0u && runStart + runBytes == at)
                        {
                            runBytes += n;
                            return;
                        }
                        flushRun();
                        runStart = at;
                        runBytes = n;
                    };

                    auto appendData = [&](uint32_t srcAddr, uint32_t qwCount)
                    {
                        const uint64_t bytes64 = static_cast<uint64_t>(qwCount) * 16ull;
                        uint32_t bytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
                        srcAddr = dmaSourceAddress(srcAddr);
                        const bool scratch = isScratchpad(srcAddr);
                        uint32_t src = translateAddress(srcAddr);
                        const uint8_t *base2;
                        uint32_t maxSz2;
                        if (scratch)
                        {
                            base2 = m_scratchpad;
                            maxSz2 = PS2_SCRATCHPAD_SIZE;
                        }
                        else
                        {
                            base2 = m_rdram;
                            maxSz2 = PS2_RAM_SIZE;
                        }

                        while (bytes > 0)
                        {
                            if (src >= maxSz2)
                                src = 0;
                            uint32_t chunk = bytes;
                            if (src + chunk > maxSz2)
                                chunk = maxSz2 - src;
                            if (chunk == 0)
                                break;
                            dmaAppend(base2 + src, chunk); // claude-dmarun
                            bytes -= chunk;
                            src += chunk;
                        }
                    };

                    auto appendVifTagData = [&](uint32_t localTagAddr)
                    {
                        localTagAddr = dmaSourceAddress(localTagAddr);
                        const bool tagScratch = isScratchpad(localTagAddr);
                        const uint32_t tagPhys = translateAddress(localTagAddr);

                        const uint8_t *localBase = tagScratch ? m_scratchpad : m_rdram;
                        const uint32_t localMax = tagScratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
                        if (tagPhys + 16u > localMax)
                            return;

                        // CHCR.TTE sends the DMAtag's upper 64 bits to the channel before
                        // the tag payload. VIF chains use those bytes for two VIFcodes.
                        dmaAppend(localBase + tagPhys + 8u, 8u); // claude-dmarun
                    };

                    const bool isVifChannel =
                        channelBase == 0x10009000u || channelBase == 0x10008000u;
                    const bool transferTagData = isVifChannel && (chcr & 0x40u) != 0u;

                    int tagsProcessed = 0;
                    uint32_t lastTagUpper = (chcr >> 16) & 0xFFFFu;

                    while (tagsProcessed < kMaxChainTags)
                    {
                        const uint32_t currentTagAddr = tagAddr;
                        const uint32_t tagSourceAddr = dmaSourceAddress(tagAddr);
                        const bool tagInSPR = isScratchpad(tagSourceAddr);
                        uint32_t physTag = 0;
                        try
                        {
                            physTag = translateAddress(tagSourceAddr);
                        }
                        catch (...)
                        {
                            break;
                        }
                        const uint8_t *tagBase;
                        uint32_t tagMax;
                        if (tagInSPR)
                        {
                            tagBase = m_scratchpad;
                            tagMax = PS2_SCRATCHPAD_SIZE;
                        }
                        else
                        {
                            tagBase = m_rdram;
                            tagMax = PS2_RAM_SIZE;
                        }
                        if (physTag + 16 > tagMax)
                            break;

                        const uint8_t *tp = tagBase + physTag;
                        uint64_t tag = loadScalar<uint64_t>(tp, 0, 16, "dma chain tag", tagAddr);
                        uint16_t tagQwc = static_cast<uint16_t>(tag & 0xFFFF);
                        uint32_t id = static_cast<uint32_t>((tag >> 28) & 0x7);
                        const bool irq = ((tag >> 31) & 0x1ull) != 0ull;
                        const uint32_t addr = static_cast<uint32_t>(tag >> 32);
                        lastTagUpper = static_cast<uint32_t>((tag >> 16) & 0xFFFFu);
                        ++tagsProcessed;

                        uint32_t dataAddr = 0;
                        bool hasPayload = (tagQwc > 0);
                        bool endChain = false;

                        switch (id)
                        {
                        case 0:
                            dataAddr = addr;
                            tagAddr = advanceDmaAddress(tagAddr, 16u);
                            endChain = true;
                            break;
                        case 1:
                            dataAddr = advanceDmaAddress(tagAddr, 16u);
                            tagAddr = advanceDmaAddress(dataAddr, static_cast<uint32_t>(tagQwc) * 16u);
                            break;
                        case 2:
                            dataAddr = advanceDmaAddress(tagAddr, 16u);
                            tagAddr = addr;
                            break;
                        case 3:
                        case 4:
                            dataAddr = addr;
                            tagAddr = advanceDmaAddress(tagAddr, 16u);
                            break;
                        case 5:
                            dataAddr = advanceDmaAddress(tagAddr, 16u);
                            {
                                const uint32_t retAddr = advanceDmaAddress(dataAddr, static_cast<uint32_t>(tagQwc) * 16u);
                                if (asp == 0u)
                                {
                                    asr0 = retAddr;
                                    asp = 1u;
                                }
                                else if (asp == 1u)
                                {
                                    asr1 = retAddr;
                                    asp = 2u;
                                }
                            }
                            tagAddr = addr;
                            break;
                        case 6:
                            dataAddr = advanceDmaAddress(tagAddr, 16u);
                            if (asp == 2u)
                            {
                                tagAddr = asr1;
                                asp = 1u;
                            }
                            else if (asp == 1u)
                            {
                                tagAddr = asr0;
                                asp = 0u;
                            }
                            else
                            {
                                endChain = true;
                            }
                            break;
                        case 7:
                            dataAddr = advanceDmaAddress(tagAddr, 16u);
                            endChain = true;
                            break;
                        default:
                            hasPayload = false;
                            endChain = true;
                            break;
                        }

                        {
                            // Diagnostic (PS2X_FRAMESTATS): matrices sent to VU1 by "UNPACK V4-32"
                            // whose 3x3 part is all zero (only a translation left). A model drawn with
                            // such matrices collapses to a single point.
                            const bool zeroDiag = lateFillDiag; // claude-dmarun: same switch, no per-tag init check
                            if (zeroDiag && channelBase == 0x10009000u && hasPayload && tagQwc >= 4u &&
                                !isScratchpad(dmaSourceAddress(dataAddr)))
                            {
                                const uint32_t vifCode = loadScalar<uint32_t>(tp, 12, 16, "dma chain tag", tagAddr);
                                if ((vifCode >> 24) == 0x6Cu)
                                {
                                    static uint32_t zeroLogs = 0u;
                                    const uint32_t phys = dataAddr & PS2_RAM_MASK;
                                    for (uint32_t q = 0; q + 4u <= tagQwc && zeroLogs < 300u; q += 4u)
                                    {
                                        if (phys + (q + 4u) * 16u > PS2_RAM_SIZE)
                                            break;
                                        float m[16];
                                        std::memcpy(m, m_rdram + phys + q * 16u, sizeof(m));
                                        bool zero3x3 = true;
                                        for (int r = 0; r < 3; ++r)
                                            for (int k = 0; k < 3; ++k)
                                                if (std::fabs(m[r * 4 + k]) > 1.0e-6f)
                                                    zero3x3 = false;
                                        const bool hasTranslation = std::fabs(m[12]) + std::fabs(m[13]) + std::fabs(m[14]) > 1.0e-6f;
                                        if (zero3x3 && hasTranslation)
                                        {
                                            ++zeroLogs;
                                            std::fprintf(stderr,
                                                         "[dma:zero-matrix] frame=%u vif=%08x data=%08x qw=%u t=(%g %g %g %g)\n",
                                                         g_ps2xFrameNo, vifCode, dataAddr, q, m[12], m[13], m[14], m[15]);
                                        }
                                    }
                                }
                            }
                        }

                        if (lateFillDiag && channelBase == 0x10009000u && hasPayload && tagQwc >= 2u &&
                            (id == 0u || id == 3u || id == 4u) && !isScratchpad(dmaSourceAddress(dataAddr)) && g_ps2xZeroRefs.size() < 512u)
                        {
                            const uint32_t phys = dataAddr & PS2_RAM_MASK;
                            if (phys + tagQwc * 16u <= PS2_RAM_SIZE && ps2xAllZero(m_rdram + phys, tagQwc * 16u))
                                g_ps2xZeroRefs.push_back({dataAddr, tagQwc, g_ps2xFrameNo});
                        }
                        if (transferTagData)
                            appendVifTagData(currentTagAddr);

                        if (hasPayload)
                            appendData(dataAddr, tagQwc);
                        if (irq && tieEnabled)
                            endChain = true;
                        if (endChain)
                            break;
                    }

                    if (runMode != 0) // claude-dmarun: the last run, before anything reads the buffer
                    {
                        const size_t before = chainBuf.size();
                        flushRun();
                        ++g_dmaRunChains;
                        if (runMode == 2)
                        {
                            const size_t startAt = chainBuf.size() - chainOld.size();
                            const bool same = chainBuf.size() >= chainOld.size() && before <= chainBuf.size() &&
                                              std::memcmp(chainBuf.data() + startAt, chainOld.data(), chainOld.size()) == 0;
                            if (!same && ++g_dmaRunBad <= 20u)
                                std::fprintf(stderr, "[dma-run] check MISMATCH channel=%08x: %zu bytes vs %zu piece by piece\n",
                                             channelBase, chainBuf.size(), chainOld.size());
                            if ((g_dmaRunChains & (g_dmaRunChains - 1u)) == 0u && g_dmaRunChains >= 1024u)
                                std::fprintf(stderr, "[dma-run] check %llu chains, %llu mismatches, %llu pieces -> %llu copies, %.1f MB\n",
                                             static_cast<unsigned long long>(g_dmaRunChains), static_cast<unsigned long long>(g_dmaRunBad),
                                             static_cast<unsigned long long>(g_dmaRunPieces), static_cast<unsigned long long>(g_dmaRunCopies),
                                             static_cast<double>(g_dmaRunBytes) / 1048576.0);
                        }
                    }

                    if (tagsProcessed >= kMaxChainTags)
                    {
                        static uint32_t limitLogs = 0u;
                        if (limitLogs < 20u)
                        {
                            ++limitLogs;
                            std::fprintf(stderr, "[dma:chain-limit] channel=%08x stopped after %d tags at tag=%08x\n",
                                         channelBase, tagsProcessed, tagAddr);
                        }
                    }
                    m_ioRegisters[channelBase + 0x30] = tagAddr;
                    m_ioRegisters[channelBase + 0x40] = asr0;
                    m_ioRegisters[channelBase + 0x50] = asr1;
                    chcr = (chcr & ~(0x3u << 4)) | ((asp & 0x3u) << 4);
                    chcr = (chcr & 0x0000FFFFu) | (lastTagUpper << 16);
                    m_ioRegisters[channelBase + 0x00] = chcr;

                    if (pooled)
                        dmaPool().lastSize[poolChannel].store(chainBuf.size(), std::memory_order_relaxed);
                    if (!chainBuf.empty())
                    {
                        PendingTransfer pt;
                        pt.fromScratchpad = false;
                        pt.srcAddr = 0;
                        pt.qwc = 0;
                        pt.chainData = std::move(chainBuf);
                        if (channelBase == 0x1000A000)
                        {
                            m_pendingGifTransfers.push_back(std::move(pt));
                        }
                        else if (channelBase == 0x10009000u)
                        {
                            m_pendingVif1Transfers.push_back(std::move(pt));
                        }
                        else if (channelBase == 0x10008000u)
                        {
                            m_pendingVif0Transfers.push_back(std::move(pt));
                        }
                    }
                    // else if (channelBase == 0x10009000u)
                    // {

                    // }
                }
                else if (qwc > 0)
                {
                    enqueueTransfer(madr, qwc);
                }

                const bool autoProcessTransfers =
                    (channelBase == 0x1000A000u) ? (m_gifPacketCallback || m_gifArbiter != nullptr) : true;
                if (autoProcessTransfers)
                {
                    processPendingTransfers();
                }
            }
        }
        return true;
    }

    if (address >= 0x10000000 && address < 0x10010000)
    {
        if (address >= 0x10000200 && address < 0x10000300)
        {
            return true;
        }
        if (address >= 0x10000000 && address < 0x10000100)
        {
            return true;
        }
    }

    return false;
}

bool PS2Memory::tryProcessScratchpadDma(uint32_t channelBase, uint32_t chcr)
{
    static constexpr uint32_t kSprFromChannel = 0x1000D000u;
    static constexpr uint32_t kSprToChannel = 0x1000D400u;
    if (channelBase != kSprFromChannel && channelBase != kSprToChannel)
        return false;

    const uint32_t mode = (chcr >> 2u) & 0x3u;
    if (mode != 0u)
        return false;

    const uint32_t qwc = m_ioRegisters[channelBase + 0x20u] & 0xFFFFu;
    const uint32_t byteCount = qwc * 16u;
    const uint32_t originalMadr = m_ioRegisters[channelBase + 0x10u] & 0x7FFFFFF0u;
    const uint32_t originalSadr = m_ioRegisters[channelBase + 0x80u] & 0x3FF0u;

    uint32_t mainOffset = 0u;
    try
    {
        mainOffset = translateAddress(originalMadr);
    }
    catch (const std::exception &)
    {
        return false;
    }

    if (mainOffset > PS2_RAM_SIZE || byteCount > PS2_RAM_SIZE - mainOffset)
        return false;

    const bool fromScratchpad = channelBase == kSprFromChannel;
    uint32_t scratchOffset = originalSadr;
    uint32_t bytesLeft = byteCount;
    uint32_t copied = 0u;
    while (bytesLeft != 0u)
    {
        const uint32_t scratchChunk = PS2_SCRATCHPAD_SIZE - scratchOffset;
        const uint32_t chunk = std::min(bytesLeft, scratchChunk);
        if (fromScratchpad)
        {
            std::memcpy(m_rdram + mainOffset + copied, m_scratchpad + scratchOffset, chunk);
            markModified(mainOffset + copied, chunk);
        }
        else
        {
            std::memcpy(m_scratchpad + scratchOffset, m_rdram + mainOffset + copied, chunk);
        }

        copied += chunk;
        bytesLeft -= chunk;
        scratchOffset = (scratchOffset + chunk) & (PS2_SCRATCHPAD_SIZE - 1u);
    }

    m_ioRegisters[channelBase + 0x10u] = (originalMadr + byteCount) & 0x7FFFFFF0u;
    m_ioRegisters[channelBase + 0x20u] = 0u;
    m_ioRegisters[channelBase + 0x80u] = (originalSadr + byteCount) & 0x3FF0u;
    completeDmacChannel(channelBase, fromScratchpad ? 8u : 9u);
    return true;
}

void PS2Memory::completeDmacChannel(uint32_t channelBase, uint32_t cause)
{
    static constexpr uint32_t kDStat = 0x1000E010u;
    m_ioRegisters[channelBase] &= ~0x100u;

    uint32_t dstat = m_ioRegisters.count(kDStat) ? m_ioRegisters[kDStat] : 0u;
    dstat |= 1u << cause;
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= 1u << 31u;
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[kDStat] = dstat;
    queueCompletedDmacCause(cause);
}


// ---- MTVU job building (EE thread) ----
// These mirror the GIF / VIF1 loops of PS2Memory::processPendingTransfers exactly: one
// item per submitGifPacket / processVIF1Data call the synchronous code would make, with
// the bytes it would have read at this moment.
namespace
{
    void mtvuBuildGifItems(PS2Memory &m, MtvuJob &job)
    {
        for (size_t idx = 0; idx < m.m_pendingGifTransfers.size(); ++idx)
        {
            auto &p = m.m_pendingGifTransfers[idx];
            if (!p.chainData.empty())
            {
                m.m_seenGifCopy = true;
                m.m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                job.addData(MtvuOp::Gif, std::move(p.chainData));
            }
            else if (p.qwc > 0)
            {
                const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
                uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
                uint32_t srcPhys = 0;
                try
                {
                    srcPhys = m.translateAddress(p.srcAddr);
                }
                catch (const std::exception &)
                {
                    continue;
                }
                const uint8_t *base = p.fromScratchpad ? m.m_scratchpad : m.m_rdram;
                const uint32_t limit = p.fromScratchpad ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft >= 16)
                {
                    if (srcPhys >= limit)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > limit)
                        chunk = limit - srcPhys;
                    if (chunk == 0)
                        break;
                    m.m_seenGifCopy = true;
                    m.m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                    job.addCopy(MtvuOp::Gif, base + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }

    void mtvuBuildVif1Items(PS2Memory &m, MtvuJob &job)
    {
        for (auto &p : m.m_pendingVif1Transfers)
        {
            if (!p.chainData.empty())
            {
                job.addData(MtvuOp::Vif1, std::move(p.chainData));
            }
            else if (p.qwc > 0)
            {
                uint32_t srcPhys = 0;
                const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
                uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
                try
                {
                    srcPhys = m.translateAddress(p.srcAddr);
                }
                catch (const std::exception &)
                {
                    continue;
                }
                const uint8_t *base = p.fromScratchpad ? m.m_scratchpad : m.m_rdram;
                const uint32_t limit = p.fromScratchpad ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= limit)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > limit)
                        chunk = limit - srcPhys;
                    if (chunk == 0)
                        break;
                    job.addCopy(MtvuOp::Vif1, base + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
}

void PS2Memory::processPendingTransfers()
{
    const bool hadGif = !m_pendingGifTransfers.empty();
    uint32_t observedGifQwc = 0u;
    for (const auto &transfer : m_pendingGifTransfers)
    {
        const uint64_t transferQwc = !transfer.chainData.empty()
                                         ? (transfer.chainData.size() / 16u)
                                         : transfer.qwc;
        observedGifQwc = static_cast<uint32_t>(std::min<uint64_t>(16u, static_cast<uint64_t>(observedGifQwc) + transferQwc));
    }
    if (observedGifQwc != 0u)
    {
        constexpr uint32_t kGifStat = 0x10003020u;
        constexpr uint32_t kGifFqcMask = 0x1F000000u;
        uint32_t &gifStat = m_ioRegisters[kGifStat];
        gifStat = (gifStat & ~kGifFqcMask) | (observedGifQwc << 24u);
        g_gifFqcClearPending = true; // cleared by the next advanceEeTimers (batching)
    }

    // MTVU: the GIF and VIF1 work below goes to the worker as one job, built from the same
    // data and in the same order as the synchronous loops (which stay as the fallback).
    const bool threaded = mtvuSubmitEnabled() && (!m_pendingGifTransfers.empty() || !m_pendingVif1Transfers.empty());
    const bool hadVif1Threaded = threaded && !m_pendingVif1Transfers.empty();
    if (threaded)
    {
        MtvuJob job;
        mtvuBuildGifItems(*this, job);
        m_pendingGifTransfers.clear();
        mtvuBuildVif1Items(*this, job);
        m_pendingVif1Transfers.clear();
        if (!job.items.empty())
        {
            job.addOp(MtvuOp::ArbiterDrain);
            Mtvu::get().ensureStarted(this);
            Mtvu::get().submit(std::move(job));
        }
        // VIF0 (below) stays on this thread; the GIF/VIF1 loops below now see empty lists.
    }

    for (size_t idx = 0; idx < m_pendingGifTransfers.size(); ++idx)
    {
        auto &p = m_pendingGifTransfers[idx];
        if (!p.chainData.empty())
        {
            m_seenGifCopy = true;
            m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
            submitGifPacket(GifPathId::Path3, p.chainData.data(), static_cast<uint32_t>(p.chainData.size()), false);
        }
        else if (p.qwc > 0)
        {
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            uint32_t srcPhys = 0;
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft >= 16)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    m_seenGifCopy = true;
                    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                    submitGifPacket(GifPathId::Path3, m_scratchpad + srcPhys, chunk, false);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft >= 16)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    m_seenGifCopy = true;
                    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                    submitGifPacket(GifPathId::Path3, m_rdram + srcPhys, chunk, false);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    m_pendingGifTransfers.clear();

    const bool hadVif0 = !m_pendingVif0Transfers.empty();
    for (auto &p : m_pendingVif0Transfers)
    {
        if (!p.chainData.empty())
        {
            processVIF0Data(p.chainData.data(), static_cast<uint32_t>(p.chainData.size()));
        }
        else if (p.qwc > 0)
        {
            uint32_t srcPhys = 0;
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF0Data(m_scratchpad + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF0Data(srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    m_pendingVif0Transfers.clear();

    const bool hadVif1 = hadVif1Threaded || !m_pendingVif1Transfers.empty();
    for (auto &p : m_pendingVif1Transfers)
    {
        if (!p.chainData.empty())
        {
            processVIF1Data(p.chainData.data(), static_cast<uint32_t>(p.chainData.size()));
        }
        else if (p.qwc > 0)
        {
            uint32_t srcPhys = 0;
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF1Data(m_scratchpad + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF1Data(srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    m_pendingVif1Transfers.clear();

    // With the worker running, the arbiter belongs to it (the queued job ends with its
    // drain), and a call that reaches here unthreaded only carried VIF0 work.
    if (m_gifArbiter && !threaded && !mtvuMustSync())
        m_gifArbiter->drain();

    static constexpr uint32_t GIF_CHANNEL = 0x1000A000;
    static constexpr uint32_t VIF0_CHANNEL = 0x10008000;
    static constexpr uint32_t VIF1_CHANNEL = 0x10009000;
    static constexpr uint32_t D_STAT = 0x1000E010u;

    auto raiseDStatChannel = [&](uint32_t channelBit)
    {
        uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
        dstat |= (1u << channelBit);

        const uint32_t status = dstat & 0x3FFu;
        const uint32_t mask = (dstat >> 16) & 0x3FFu;
        if ((status & mask) != 0u)
            dstat |= (1u << 31);
        else
            dstat &= ~(1u << 31);

        m_ioRegisters[D_STAT] = dstat;
    };

    if (hadGif)
    {
        raiseDStatChannel(2u); // GIF channel
        queueCompletedDmacCause(2u);
        m_ioRegisters[GIF_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[GIF_CHANNEL + 0x20] = 0;
    }
    if (hadVif0)
    {
        raiseDStatChannel(0u); // VIF0 channel
        queueCompletedDmacCause(0u);
        m_ioRegisters[VIF0_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[VIF0_CHANNEL + 0x20] = 0;
    }
    if (hadVif1)
    {
        raiseDStatChannel(1u); // VIF1 channel
        queueCompletedDmacCause(1u);
        m_ioRegisters[VIF1_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[VIF1_CHANNEL + 0x20] = 0;
    }
}

void PS2Memory::queueCompletedDmacCause(uint32_t cause)
{
    std::lock_guard<std::mutex> lock(m_completedDmacMutex);
    m_completedDmacCauses.push_back(cause);
}

std::vector<uint32_t> PS2Memory::consumeCompletedDmacCauses()
{
    std::lock_guard<std::mutex> lock(m_completedDmacMutex);
    std::vector<uint32_t> causes;
    causes.swap(m_completedDmacCauses);
    return causes;
}

void PS2Memory::flushMaskedPath3Packets(bool drainImmediately)
{
    mtvuSync(kMtvuGifFromEe);
    if (m_path3Masked || m_path3MaskedFifo.empty())
        return;

    auto emit = [&](const uint8_t *packetData, uint32_t packetSize)
    {
        if (m_gifArbiter)
            m_gifArbiter->submit(GifPathId::Path3, packetData, packetSize, false);
        else if (m_gifPacketCallback)
            m_gifPacketCallback(packetData, packetSize);
    };

    for (const auto &packet : m_path3MaskedFifo)
    {
        if (packet.size() >= 16u)
            emit(packet.data(), static_cast<uint32_t>(packet.size()));
    }
    m_path3MaskedFifo.clear();

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();
}

void PS2Memory::submitGifPacket(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool drainImmediately, bool path2DirectHl)
{
    mtvuSync(kMtvuGifFromEe);
    if (!data || sizeBytes < 16)
        return;
    gifCaptureRecord(static_cast<uint32_t>(pathId), data, sizeBytes);

    if (pathId == GifPathId::Path3)
    {
        if (m_path3Masked)
        {
            m_path3MaskedFifo.emplace_back(data, data + sizeBytes);
            return;
        }
        flushMaskedPath3Packets(false);
    }

    if (m_gifArbiter)
        m_gifArbiter->submit(pathId, data, sizeBytes, path2DirectHl);
    else if (m_gifPacketCallback)
        m_gifPacketCallback(data, sizeBytes);

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();
}

void PS2Memory::processGIFPacket(uint32_t srcPhysAddr, uint32_t qwCount)
{
    mtvuSync(kMtvuGifFromEe);
    if (!m_rdram || qwCount == 0)
        return;
    const uint64_t bytes64 = static_cast<uint64_t>(qwCount) * 16ull;
    uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
    uint32_t bytesLeft = sizeBytes;
    while (bytesLeft >= 16)
    {
        if (srcPhysAddr >= PS2_RAM_SIZE)
            srcPhysAddr = 0;
        uint32_t chunk = bytesLeft;
        if (srcPhysAddr + chunk > PS2_RAM_SIZE)
            chunk = PS2_RAM_SIZE - srcPhysAddr;
        if (chunk == 0)
            break;

        m_seenGifCopy = true;
        m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
        submitGifPacket(GifPathId::Path3, m_rdram + srcPhysAddr, chunk);

        bytesLeft -= chunk;
        srcPhysAddr += chunk;
    }
}

void PS2Memory::processGIFPacket(const uint8_t *data, uint32_t sizeBytes)
{
    mtvuSync(kMtvuGifFromEe);
    if (m_gifArbiter)
        submitGifPacket(GifPathId::Path3, data, sizeBytes);
    else if (m_gifPacketCallback && data && sizeBytes >= 16)
        m_gifPacketCallback(data, sizeBytes);
}

bool PS2Memory::tryProcessNativeGifImageUploadChain(GS &gs, uint32_t tadr, uint32_t chcr)
{
    static constexpr uint32_t GIF_CHANNEL = 0x1000A000u;
    static constexpr uint32_t D_STAT = 0x1000E010u;
    static constexpr uint32_t D_CTRL = 0x1000E000u;

    if (mtvuMustSync())
    {
        // These fast paths read m_path3Masked / the arbiter and draw on this thread, so they
        // only run when the worker has nothing pending; otherwise the caller falls back to
        // the normal GIF DMA, which is queued in order.
        if (g_mtvuStrict)
            Mtvu::get().sync(kMtvuStrict);
        else if (!Mtvu::get().idle())
            return false;
    }
    if (!m_rdram || !m_gsVRAM || m_path3Masked)
        return false;
    if (m_gifArbiter && !m_gifArbiter->empty())
        return false;
    if ((chcr & 0x100u) == 0u || ((chcr >> 2u) & 0x3u) != 1u)
        return false;
    if ((chcr & (1u << 7u)) != 0u || ((chcr >> 4u) & 0x3u) != 0u)
        return false;

    const auto dctrlIt = m_ioRegisters.find(D_CTRL);
    if (dctrlIt != m_ioRegisters.end() && ((dctrlIt->second & 0x1u) == 0u))
        return false;

    auto resolveContiguous = [&](uint32_t guestAddr, uint32_t bytes, const uint8_t *&out) -> bool
    {
        try
        {
            const bool scratch = isScratchpad(guestAddr);
            const uint32_t phys = translateAddress(guestAddr);
            const uint8_t *base = scratch ? m_scratchpad : m_rdram;
            const uint32_t limit = scratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
            if (!base || phys > limit || bytes > limit - phys)
                return false;
            out = base + phys;
            return true;
        }
        catch (const std::exception &)
        {
            return false;
        }
    };

    auto loadDmaTagAt = [&](uint32_t guestAddr, DmaTagView &out) -> bool
    {
        const uint8_t *ptr = nullptr;
        if (!resolveContiguous(guestAddr, 16u, ptr))
            return false;
        out = decodeDmaTag(loadScalar<uint64_t>(ptr, 0u, 16u, "native gif dma tag", guestAddr));
        return true;
    };

    auto decodeSetupPayload = [&](const uint8_t *payload, uint64_t (&regs)[4]) -> bool
    {
        const uint64_t tagLo = loadScalar<uint64_t>(payload, 0u, 80u, "native gif setup tag", 0u);
        const uint64_t tagHi = loadScalar<uint64_t>(payload, 8u, 80u, "native gif setup regs", 0u);
        if (gifTagNloop(tagLo) != 4u ||
            gifTagFlg(tagLo) != GIF_FMT_PACKED ||
            gifTagNreg(tagLo) != 1u ||
            (tagHi & 0xFull) != 0x0Eull)
        {
            return false;
        }

        static constexpr uint8_t kExpectedRegs[4] = {
            GS_REG_BITBLTBUF,
            GS_REG_TRXPOS,
            GS_REG_TRXREG,
            GS_REG_TRXDIR,
        };

        uint32_t offset = 16u;
        for (uint32_t i = 0; i < 4u; ++i)
        {
            regs[i] = loadScalar<uint64_t>(payload, offset, 80u, "native gif setup value", 0u);
            const uint64_t reg = loadScalar<uint64_t>(payload, offset + 8u, 80u, "native gif setup register", 0u);
            if ((reg & 0xFFu) != kExpectedRegs[i])
                return false;
            offset += 16u;
        }

        const uint32_t trxdirMode = static_cast<uint32_t>(regs[3] & 0x3ull);
        const uint32_t rrw = static_cast<uint32_t>(regs[2] & 0xFFFull);
        const uint32_t rrh = static_cast<uint32_t>((regs[2] >> 32u) & 0xFFFull);
        return trxdirMode == 0u && rrw != 0u && rrh != 0u;
    };

    DmaTagView setupTag{};
    if (!loadDmaTagAt(tadr, setupTag) ||
        setupTag.id != 1u ||
        setupTag.qwc != 5u ||
        setupTag.irq)
    {
        return false;
    }

    const uint8_t *setupPayload = nullptr;
    const uint32_t setupPayloadAddr = tadr + 16u;
    if (!resolveContiguous(setupPayloadAddr, 5u * 16u, setupPayload))
        return false;

    uint64_t setupRegs[4] = {};
    if (!decodeSetupPayload(setupPayload, setupRegs))
        return false;

    uint32_t imageTagDmaAddr = setupPayloadAddr + 5u * 16u;
    DmaTagView imageTagDma{};
    if (!loadDmaTagAt(imageTagDmaAddr, imageTagDma) ||
        imageTagDma.id != 1u ||
        imageTagDma.qwc != 1u ||
        imageTagDma.irq)
    {
        return false;
    }

    const uint8_t *imageGifTag = nullptr;
    if (!resolveContiguous(imageTagDmaAddr + 16u, 16u, imageGifTag))
        return false;

    const uint64_t imageTagLo = loadScalar<uint64_t>(imageGifTag, 0u, 16u, "native gif image tag", imageTagDmaAddr + 16u);
    if (gifTagFlg(imageTagLo) != GIF_FMT_IMAGE)
        return false;

    const uint32_t imageQwc = gifTagNloop(imageTagLo);
    if (imageQwc == 0u)
        return false;

    const uint64_t imageBytes64 = static_cast<uint64_t>(imageQwc) * 16ull;
    if (imageBytes64 > 0xFFFFFFFFull)
        return false;
    const uint32_t imageBytes = static_cast<uint32_t>(imageBytes64);

    const uint32_t payloadTagAddr = imageTagDmaAddr + 32u;
    DmaTagView payloadTag{};
    if (!loadDmaTagAt(payloadTagAddr, payloadTag) ||
        payloadTag.qwc != imageQwc ||
        payloadTag.irq)
    {
        return false;
    }

    uint32_t imageDataAddr = 0u;
    uint32_t finalTadr = payloadTagAddr;
    uint32_t lastTagUpper = payloadTag.upper;
    if (payloadTag.id == 3u || payloadTag.id == 4u)
    {
        imageDataAddr = payloadTag.addr;
        const uint32_t terminalTagAddr = payloadTagAddr + 16u;
        DmaTagView terminalTag{};
        if (!loadDmaTagAt(terminalTagAddr, terminalTag) ||
            terminalTag.qwc != 0u ||
            terminalTag.irq ||
            (terminalTag.id != 0u && terminalTag.id != 7u))
        {
            return false;
        }
        finalTadr = (terminalTag.id == 0u) ? (terminalTagAddr + 16u) : terminalTagAddr;
        lastTagUpper = terminalTag.upper;
    }
    else if (payloadTag.id == 7u)
    {
        imageDataAddr = payloadTagAddr + 16u;
        finalTadr = payloadTagAddr;
    }
    else
    {
        return false;
    }

    const uint8_t *imageData = nullptr;
    if (!resolveContiguous(imageDataAddr, imageBytes, imageData))
        return false;

    m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);
    m_seenGifCopy = true;
    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
    gs.uploadImageNative(setupRegs[0], setupRegs[1], setupRegs[2], setupRegs[3], imageData, imageBytes);

    m_ioRegisters[GIF_CHANNEL + 0x30u] = finalTadr;
    m_ioRegisters[GIF_CHANNEL + 0x40u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x50u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x00u] = ((chcr & 0x0000FFFFu) | (lastTagUpper << 16u)) & ~0x100u;
    m_ioRegisters[GIF_CHANNEL + 0x20u] = 0u;

    uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
    dstat |= (1u << 2u);
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= (1u << 31u);
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[D_STAT] = dstat;
    queueCompletedDmacCause(2u);
    return true;
}

bool PS2Memory::tryProcessNativeGifPackedChain(GS &gs, uint32_t tadr, uint32_t chcr)
{
    static constexpr uint32_t GIF_CHANNEL = 0x1000A000u;
    static constexpr uint32_t D_STAT = 0x1000E010u;
    static constexpr uint32_t D_CTRL = 0x1000E000u;

    if (mtvuMustSync())
    {
        // These fast paths read m_path3Masked / the arbiter and draw on this thread, so they
        // only run when the worker has nothing pending; otherwise the caller falls back to
        // the normal GIF DMA, which is queued in order.
        if (g_mtvuStrict)
            Mtvu::get().sync(kMtvuStrict);
        else if (!Mtvu::get().idle())
            return false;
    }
    if (!m_rdram || !m_gsVRAM || m_path3Masked)
        return false;
    if (m_gifArbiter && !m_gifArbiter->empty())
        return false;
    if ((chcr & 0x100u) == 0u || ((chcr >> 2u) & 0x3u) != 1u)
        return false;
    if ((chcr & (1u << 7u)) != 0u || ((chcr >> 4u) & 0x3u) != 0u)
        return false;

    const auto dctrlIt = m_ioRegisters.find(D_CTRL);
    if (dctrlIt != m_ioRegisters.end() && ((dctrlIt->second & 0x1u) == 0u))
        return false;

    auto resolveContiguous = [&](uint32_t guestAddr, uint32_t bytes, const uint8_t *&out) -> bool
    {
        try
        {
            const bool scratch = isScratchpad(guestAddr);
            const uint32_t phys = translateAddress(guestAddr);
            const uint8_t *base = scratch ? m_scratchpad : m_rdram;
            const uint32_t limit = scratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
            if (!base || phys > limit || bytes > limit - phys)
                return false;
            out = base + phys;
            return true;
        }
        catch (const std::exception &)
        {
            return false;
        }
    };

    const uint8_t *tagPtr = nullptr;
    if (!resolveContiguous(tadr, 16u, tagPtr))
        return false;

    const DmaTagView tag = decodeDmaTag(loadScalar<uint64_t>(tagPtr, 0u, 16u, "native packed gif dma tag", tadr));
    if (tag.id != 7u || tag.qwc == 0u || tag.irq)
        return false;

    const uint64_t payloadBytes64 = static_cast<uint64_t>(tag.qwc) * 16ull;
    if (payloadBytes64 > 0xFFFFFFFFull)
        return false;
    const uint32_t payloadBytes = static_cast<uint32_t>(payloadBytes64);

    const uint8_t *payload = nullptr;
    if (!resolveContiguous(tadr + 16u, payloadBytes, payload))
        return false;
    gifCaptureRecord(4u, payload, payloadBytes);
    if (!gs.processNativePackedGIFPacket(payload, payloadBytes))
        return false;

    m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);
    m_seenGifCopy = true;
    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);

    m_ioRegisters[GIF_CHANNEL + 0x30u] = tadr;
    m_ioRegisters[GIF_CHANNEL + 0x40u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x50u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x00u] = ((chcr & 0x0000FFFFu) | (tag.upper << 16u)) & ~0x100u;
    m_ioRegisters[GIF_CHANNEL + 0x20u] = 0u;

    uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
    dstat |= (1u << 2u);
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= (1u << 31u);
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[D_STAT] = dstat;
    queueCompletedDmacCause(2u);
    return true;
}

int PS2Memory::pollDmaRegisters()
{
    return 0;
}

uint32_t PS2Memory::readIORegister(uint32_t address)
{
    if (mtvuMustSync())
    {
        // GIF_STAT reports the PATH3 mask, which VIF1 (MSKPATH3) changes on the worker.
        // The other VIF1/GIF register reads return values only the EE writes.
        if (address == 0x10003020u)
            Mtvu::get().sync(kMtvuGifReg);
        else if (isGsPrivReg(address) && ((address - PS2_GS_PRIV_REG_BASE) & ~0x7u) > kGsCsrRegOffset)
            Mtvu::get().sync(kMtvuGsPrivRead);
        else if (g_mtvuStrict)
            Mtvu::get().sync(kMtvuStrict);
    }
    size_t timerIndex = 0u;
    uint32_t timerOffset = 0u;
    if (decodeEeTimerRegister(address, timerIndex, timerOffset))
    {
        if (eeTimerBatchOn() && g_eeTimerPending != 0u)
            g_eeTimerDeferredMask |= eeTimerFlush(*this);
        const EeTimer &timer = m_eeTimers[timerIndex];
        switch (timerOffset)
        {
        case kEeTimerCountOffset:
            return timer.count & 0xFFFFu;
        case kEeTimerModeOffset:
            return timer.mode & (kEeTimerModeConfigMask | kEeTimerModeStatusMask);
        case kEeTimerCompareOffset:
            return timer.compare & 0xFFFFu;
        case kEeTimerHoldOffset:
            return timer.hold & 0xFFFFu;
        default:
            return 0u;
        }
    }

    if (isGsPrivReg(address))
    {
        // NB: unreachable from read8/16/32/64 today, same reasoning as the write
        // path above; kept correct for direct callers.
        const uint32_t off = address & 7u;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            return static_cast<uint32_t>((gsCsrRead(gs_regs.csr.load()) >> (off * 8u)) & 0xFFFFFFFFull);
        }
        if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            return static_cast<uint32_t>((*reg >> (off * 8u)) & 0xFFFFFFFFull);
        }
        return 0u;
    }

    if (address >= 0x10002000 && address <= 0x10002030)
    {
        uint32_t val = 0;
        switch (address)
        {
        case 0x10002000:
            val = m_ioRegisters[address];
            break;
        case 0x10002010:
            val = m_ioRegisters[address] & ~(1u << 31);
            break;
        case 0x10002020:
        case 0x10002030:
            val = m_ioRegisters[address];
            break;
        default:
            val = 0;
            break;
        }
        return val;
    }

    if (address == 0x10003020u) // GIF_STAT
    {
        uint32_t stat = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        const uint32_t mode = m_ioRegisters.count(0x10003010u) ? m_ioRegisters[0x10003010u] : 0u;
        const uint32_t ctrl = m_ioRegisters.count(0x10003000u) ? m_ioRegisters[0x10003000u] : 0u;

        // M3R and IMT mirror GIF_MODE, PSE mirrors GIF_CTRL, and M3P is the
        // effective PATH3 mask controlled by the VIF1 MSKPATH3 command.
        stat = (stat & ~0xFu) |
               (mode & 0x1u) |
               (m_path3Masked ? 0x2u : 0u) |
               (mode & 0x4u) |
               (ctrl & 0x8u);
        return stat;
    }

    if (address >= 0x10000000 && address < 0x10010000)
    {
        if (address >= 0x10008000 && address < 0x1000F000)
        {
            if ((address & 0xFF) == 0x00)
            {
                uint32_t channelStatus = m_ioRegisters[address] & ~0x100u;
                m_ioRegisters[address] = channelStatus;
                return channelStatus;
            }
        }

        if (address >= 0x10000200 && address < 0x10000300)
        {
            return 0;
        }

        if (address >= 0x1000F200 && address <= 0x1000F260)
        {
            if (address == 0x1000F230)
            {
                return 0x60000;
            }
            if (address == 0x1000F240)
            {
                return 0xF0000002;
            }
            return 0;
        }
    }

    auto it = m_ioRegisters.find(address);
    if (it != m_ioRegisters.end())
    {
        return it->second;
    }

    return 0;
}

void PS2Memory::registerCodeRegion(uint32_t start, uint32_t end)
{
    if (end <= start)
    {
        std::cerr << "Ignoring invalid code region: start=0x" << std::hex << start
                  << " end=0x" << end << std::dec << std::endl;
        return;
    }

    if ((end - start) > PS2_RAM_SIZE)
    {
        std::cerr << "Ignoring oversized code region: start=0x" << std::hex << start
                  << " end=0x" << end << std::dec << std::endl;
        return;
    }

    for (const auto &existing : m_codeRegions)
    {
        if (existing.start == start && existing.end == end)
        {
            return;
        }
    }

    CodeRegion region;
    region.start = start;
    region.end = end;

    size_t sizeInWords = (end - start + 3u) / 4u;
    region.modified.resize(sizeInWords, false);

    m_codeRegions.push_back(region);
    RUNTIME_LOG("Registered code region: " << std::hex << start << " - " << end << std::dec);
}

bool PS2Memory::isAddressInRegion(uint32_t address, const CodeRegion &region)
{
    return (address >= region.start && address < region.end);
}

bool PS2Memory::isCodeAddress(uint32_t address) const
{
    for (const auto &region : m_codeRegions)
    {
        if (address >= region.start && address < region.end)
        {
            return true;
        }
    }
    return false;
}

void PS2Memory::markModified(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size())
            {
                region.modified[bitIndex] = true;
                RUNTIME_LOG("Marked code at " << std::hex << addr << std::dec << " as modified");
            }
        }
    }
}

bool PS2Memory::isCodeModified(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return false;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (const auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size() && region.modified[bitIndex])
            {
                return true; // Found modified code
            }
        }
    }

    return false; // No modifications found
}

void PS2Memory::clearModifiedFlag(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size())
            {
                region.modified[bitIndex] = false;
            }
        }
    }
}
