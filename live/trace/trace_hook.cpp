// Function-entry trace for the vuaot-trace build (diagnostic only).
// Every recompiled game function calls ps2_log::g_ps2xFnEntryHook on entry. This file installs
// a hook that does nothing until F7 is pressed in the game window; then, on the game thread,
// it counts every game function entered over the next PS2X_FNHOOK_FRAMES display flips
// (default 60), and logs:
//   [fn-trace] begin id=N frame=F
//   [fn-trace] id=N seq=K name          the first 600 entries, in order
//   [fn-trace] id=N calls=C name        every function seen, most calls first
//   [fn-trace] end id=N frames=F functions=M
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace ps2_log
{
    extern void (*g_ps2xFnEntryHook)(const char *name);
}
extern uint32_t g_ps2xFrameNo; // display flips so far (Stubs/GS.cpp)

extern "C" __declspec(dllimport) short __stdcall GetAsyncKeyState(int key);
extern "C" __declspec(dllimport) void *__stdcall GetForegroundWindow();
extern "C" __declspec(dllimport) unsigned long __stdcall GetWindowThreadProcessId(void *window, unsigned long *pid);
extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentProcessId();

extern uint8_t *g_shcRdram; // guest RAM (claude-vuaot/ps2_runtime_fusion.cpp)

namespace
{
    // ---- Ring probe (judgement ring speed investigation) --------------------------------
    // Every game frame (entry of the frame wait sub_002203D0) logs
    //   [ring] frame=N ms=T dt=D handlers=H counter=C flips=F
    // ms: host time; handlers: calls of the game's vblank handler sub_002202F0 since the last
    // frame; counter: the game's vblank counter (gp-0x7DCC). F6 in the game window copies all
    // guest RAM at each of the next kBurstFrames frame boundaries and writes them in the
    // background to <PS2X_RING_DIR>\ring-<burst>-<k>.ram (+ ring-<burst>.txt with the timing).
    constexpr unsigned kBurstFrames = 12;
    constexpr size_t kRamBytes = 32u << 20;
    std::atomic<bool> g_burstRequest{false};
    std::atomic<bool> g_burstWriting{false};
    bool g_ringProbe = false;

    struct RingProbe
    {
        const char *handlerName = nullptr;
        const char *frameName = nullptr;
        unsigned handlers = 0;
        unsigned frame = 0;
        double lastMs = 0.0;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        unsigned burst = 0;
        unsigned burstLeft = 0;
        std::vector<std::vector<uint8_t>> copies;
        std::string meta;
    };

    void ringFrame(RingProbe &p)
    {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - p.start).count();
        uint32_t counter = 0;
        if (g_shcRdram)
            std::memcpy(&counter, g_shcRdram + (0x4479f0u - 0x7dccu), sizeof(counter));
        char line[200];
        std::snprintf(line, sizeof(line), "[ring] frame=%u ms=%.2f dt=%.2f handlers=%u counter=%u flips=%u\n",
                      p.frame, ms, ms - p.lastMs, p.handlers, counter, g_ps2xFrameNo);
        std::fputs(line, stderr);
        p.lastMs = ms;
        p.handlers = 0;
        ++p.frame;

        if (p.burstLeft == 0 && g_burstRequest.exchange(false))
        {
            if (g_burstWriting.load() || !g_shcRdram)
                std::fprintf(stderr, "[ring] F6 ignored (previous burst still being written)\n");
            else
            {
                ++p.burst;
                p.burstLeft = kBurstFrames;
                p.copies.clear();
                p.meta.clear();
                std::fprintf(stderr, "[ring] burst %u starts at frame %u\n", p.burst, p.frame);
            }
        }
        if (p.burstLeft != 0)
        {
            p.copies.emplace_back(g_shcRdram, g_shcRdram + kRamBytes);
            p.meta += line;
            if (--p.burstLeft == 0)
            {
                g_burstWriting.store(true);
                std::thread([copies = std::move(p.copies), meta = std::move(p.meta), burst = p.burst]
                {
                    const char *dir = std::getenv("PS2X_RING_DIR");
                    const std::string base = std::string(dir ? dir : ".") + "\\ring-" + std::to_string(burst);
                    for (size_t k = 0; k < copies.size(); ++k)
                        if (FILE *f = std::fopen((base + "-" + std::to_string(k) + ".ram").c_str(), "wb"))
                        {
                            std::fwrite(copies[k].data(), 1, copies[k].size(), f);
                            std::fclose(f);
                        }
                    if (FILE *f = std::fopen((base + ".txt").c_str(), "w"))
                    {
                        std::fputs(meta.c_str(), f);
                        std::fclose(f);
                    }
                    std::fprintf(stderr, "[ring] burst %u written: %s-0..%zu.ram\n", burst, base.c_str(), copies.size() - 1);
                    g_burstWriting.store(false);
                }).detach();
                p.copies = {};
                p.meta = {};
            }
        }
    }

    void ringProbe(const char *name)
    {
        static RingProbe p;
        if (name == p.handlerName)
        {
            ++p.handlers;
            return;
        }
        if (name == p.frameName)
        {
            ringFrame(p);
            return;
        }
        if (!p.handlerName && std::strcmp(name, "sub_002202F0_0x2202f0") == 0)
        {
            p.handlerName = name;
            ++p.handlers;
        }
        else if (!p.frameName && std::strcmp(name, "sub_002203D0_0x2203d0") == 0)
        {
            p.frameName = name;
            ringFrame(p);
        }
    }
    // -------------------------------------------------------------------------------------

    std::atomic<unsigned> g_request{0}; // trace id requested by F7, taken by the first thread to enter a function
    std::atomic<bool> g_busy{false};
    uint32_t g_frames = 60;
    // PS2X_FNHOOK_AT_MS=<ms>: start one trace that many ms after start-up and stop it after
    // PS2X_FNHOOK_MS (default 3000) ms or g_frames flips, whichever comes first (boot checks).
    uint32_t g_traceMs = 0;

    struct Trace
    {
        unsigned id = 0;
        uint32_t endFrame = 0;
        uint32_t startFrame = 0;
        std::unordered_map<const char *, uint64_t> counts;
        std::vector<const char *> sequence;
        std::chrono::steady_clock::time_point endTime{};
        const char *tail[64] = {};
        uint64_t tailPos = 0;
    };

    void finish(Trace &t)
    {
        std::vector<std::pair<const char *, uint64_t>> rows(t.counts.begin(), t.counts.end());
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
        for (size_t i = 0; i < t.sequence.size(); ++i)
            std::fprintf(stderr, "[fn-trace] id=%u seq=%zu %s\n", t.id, i, t.sequence[i]);
        for (uint64_t i = t.tailPos > 64 ? t.tailPos - 64 : 0; i < t.tailPos; ++i)
            std::fprintf(stderr, "[fn-trace] id=%u last=%llu %s" "\n", t.id, static_cast<unsigned long long>(i), t.tail[i % 64]);
        t.tailPos = 0;
        for (const auto &[name, count] : rows)
            std::fprintf(stderr, "[fn-trace] id=%u calls=%llu %s\n", t.id, static_cast<unsigned long long>(count), name);
        std::fprintf(stderr, "[fn-trace] end id=%u frames=%u functions=%zu\n", t.id, g_ps2xFrameNo - t.startFrame, rows.size());
        std::fflush(stderr);
        t.counts.clear();
        t.sequence.clear();
        t.id = 0;
        g_busy.store(false);
    }

    // PS2X_WATCH32=<hex guest address>: logs which game function was running when the 32-bit word
    // there changed (seen at the next function entry), first 200 changes plus counts at flip 900.
    uint32_t g_watchAddr = 0;
    void watch(const char *name)
    {
        static uint32_t last = 0;
        static const char *prev = "?";
        static unsigned changes = 0;
        static bool reported = false;
        static std::unordered_map<const char *, unsigned> by;
        if (!g_shcRdram)
            return;
        uint32_t v;
        std::memcpy(&v, g_shcRdram + g_watchAddr, 4);
        if (v != last)
        {
            if (changes < 200)
                std::fprintf(stderr, "[watch] flip=%u %08x -> %08x during %s (next %s)\n", g_ps2xFrameNo, last, v, prev, name);
            ++changes;
            ++by[prev];
            last = v;
        }
        prev = name;
        if (!reported && g_ps2xFrameNo >= 900)
        {
            reported = true;
            for (const auto &[fn, c] : by)
                std::fprintf(stderr, "[watch] total %u during %s\n", c, fn);
        }
    }

    void hook(const char *name)
    {
        if (g_watchAddr)
            watch(name);
        if (g_ringProbe)
            ringProbe(name);
        static thread_local Trace t;
        if (t.id == 0)
        {
            if (g_request.load(std::memory_order_relaxed) == 0)
                return;
            const unsigned id = g_request.exchange(0);
            if (id == 0)
                return;
            t.id = id;
            t.startFrame = g_ps2xFrameNo;
            t.endFrame = g_ps2xFrameNo + g_frames;
            t.endTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(g_traceMs);
            std::fprintf(stderr, "[fn-trace] begin id=%u frame=%u\n", id, t.startFrame);
        }
        if (static_cast<int32_t>(g_ps2xFrameNo - t.endFrame) >= 0 ||
            (g_traceMs != 0 && std::chrono::steady_clock::now() >= t.endTime))
        {
            finish(t);
            return;
        }
        ++t.counts[name];
        if (t.sequence.size() < 600)
            t.sequence.push_back(name);
        if (std::strcmp(name, "sub_004080E0_0x4080e0") != 0 && std::strcmp(name, "sub_002202F0_0x2202f0") != 0 &&
            std::strcmp(name, "sub_00408330_0x408330") != 0)
            t.tail[t.tailPos++ % 64] = name; // interrupt handlers left out
    }

    struct Install
    {
        Install()
        {
            const char *v = std::getenv("PS2X_FNHOOK");
            if (!v || v[0] != '1')
                return;
            if (const char *f = std::getenv("PS2X_FNHOOK_FRAMES"))
                g_frames = static_cast<uint32_t>(std::max(1, std::atoi(f)));
            ps2_log::g_ps2xFnEntryHook = hook;
            if (const char *w = std::getenv("PS2X_WATCH32"))
                g_watchAddr = static_cast<uint32_t>(std::strtoul(w, nullptr, 16)) & 0x1fffffcu;
            {
                const char *r = std::getenv("PS2X_RING_PROBE");
                g_ringProbe = !(r && r[0] == '0'); // on in the trace build unless PS2X_RING_PROBE=0
                if (g_ringProbe)
                    std::fprintf(stderr, "[ring] probe on: per-frame [ring] lines; F6 saves %u frames of RAM\n", kBurstFrames);
            }
            std::fprintf(stderr, "[fn-trace] F7 in the game window records the game functions run over %u frames\n", g_frames);
            // PS2X_FNHOOK_AT=<frame>: also start one trace by itself at that frame (offline check).
            const char *at = std::getenv("PS2X_FNHOOK_AT");
            const uint32_t autoFrame = at ? static_cast<uint32_t>(std::atoi(at)) : 0u;
            const char *atMs = std::getenv("PS2X_FNHOOK_AT_MS");
            if (atMs)
            {
                const char *len = std::getenv("PS2X_FNHOOK_MS");
                g_traceMs = static_cast<uint32_t>(len ? std::atoi(len) : 3000);
                const unsigned delay = static_cast<unsigned>(std::atoi(atMs));
                std::thread([delay]
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                    if (!g_busy.exchange(true))
                        g_request.store(1000);
                }).detach();
            }
            std::thread([autoFrame]
            {
                bool autoDone = autoFrame == 0u;
                bool wasDown = false;
                unsigned next = 0;
                for (;;)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    unsigned long pid = 0;
                    void *front = GetForegroundWindow();
                    const bool ours = front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId();
                    const bool down = ours && (GetAsyncKeyState(0x76 /* VK_F7 */) & 0x8000) != 0;
                    static bool f6WasDown = false;
                    const bool f6 = ours && (GetAsyncKeyState(0x75 /* VK_F6 */) & 0x8000) != 0;
                    if (g_ringProbe && f6 && !f6WasDown)
                    {
                        g_burstRequest.store(true);
                        std::fprintf(stderr, "[ring] F6: RAM burst requested at frame %u\n", g_ps2xFrameNo);
                    }
                    f6WasDown = f6;
                    // PS2X_RING_AT=<flip>: also request one burst by itself at that flip (offline check).
                    static const char *ringAt = std::getenv("PS2X_RING_AT");
                    static bool ringAtDone = !ringAt;
                    if (g_ringProbe && !ringAtDone && g_ps2xFrameNo >= static_cast<uint32_t>(std::atoi(ringAt)))
                    {
                        ringAtDone = true;
                        g_burstRequest.store(true);
                        std::fprintf(stderr, "[ring] PS2X_RING_AT: RAM burst requested at frame %u\n", g_ps2xFrameNo);
                    }
                    const bool autoNow = !autoDone && g_ps2xFrameNo >= autoFrame;
                    if (autoNow)
                        autoDone = true;
                    if ((autoNow || (down && !wasDown)) && !g_busy.exchange(true))
                    {
                        g_request.store(++next);
                        std::fprintf(stderr, "[fn-trace] F7: trace %u requested at frame %u\n", next, g_ps2xFrameNo);
                    }
                    wasDown = down;
                }
            }).detach();
        }
    } g_install;
}
