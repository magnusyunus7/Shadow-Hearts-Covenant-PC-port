// gsbench (claude-gsraster): times the live threaded GS frontend + CPU backend replaying a GS
// capture (VRAM snapshot + GIF packets, e.g. an F9 flip history .pre/.pre.gif) with the same GS
// settings as the game launcher, and prints an FNV-1a hash of the final VRAM so two backends can
// be compared for speed and output.
// usage: gsbench <cpu|amd> <sprite.spv> <passes> <in.vram> <in.gif> [out.vram]
// (was: Offline GS throughput benchmark: replays GS captures (VRAM snapshot + GIF packets,
// written by PS2X_GSDUMP) through the threaded GS frontend, the same path the game uses.
// usage: gsbench <cpu|amd|nvidia> <passes> <sprite.spv> <capture.bin>...
// Prints one line: total seconds, per-capture best time and a VRAM checksum (FNV-1a of
// VRAM after every capture), so two frontends can be compared for speed and output.
#include "gpu_replay.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

// The frontend's MTVU sync hook lives in the game's PS2_MEMORY.obj; nothing to sync here.
namespace ps2x_prof { void start(void *gameThreadNativeHandle); }
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
void ps2x_mtvuSync(int) {}
void ps2x_mtvuSetGsWriteRegister(void (*)(void *, unsigned char, unsigned long long), void *) {}
bool ps2x_mtvuDeferVsyncMark(const unsigned long long *const) { return false; }
bool ps2x_mtvuOnWorkerThread() { return false; }
bool ps2x_mtvuDeferGsWriteRegister(unsigned char, unsigned long long) { return false; }
bool ps2x_mtvuActive() { return false; }



static uint64_t fnv(const uint8_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

int main(int argc, char **argv)
try
{
    if (argc < 6)
    {
        std::fprintf(stderr, "usage: gsbench <cpu|amd> <sprite.spv> <passes> <in.vram> <in.gif> [out.vram]\n");
        return 1;
    }
    const bool gpu = std::string(argv[1]) == "amd";
    const int passes = std::max(1, std::atoi(argv[3]));
    // Same GS settings as run-vulkan-test.cmd --fusion-test.
    _putenv_s("PS2X_GS_THREAD", "1");
    if (!std::getenv("PS2X_GS_WORKERS"))
        _putenv_s("PS2X_GS_WORKERS", "8");
    if (!std::getenv("PS2X_GS_QUEUE"))
        _putenv_s("PS2X_GS_QUEUE", "512");
    if (!std::getenv("PS2X_GS_SMALL_RUN_PIXELS"))
        _putenv_s("PS2X_GS_SMALL_RUN_PIXELS", "2048");
    if (!std::getenv("PS2X_GS_VULKAN_BATCH"))
        _putenv_s("PS2X_GS_VULKAN_BATCH", "0");
    std::vector<uint8_t> start(PS2_GS_VRAM_SIZE);
    std::ifstream vin(argv[4], std::ios::binary);
    if (!vin.read(reinterpret_cast<char *>(start.data()), start.size()))
        return 2;
    std::vector<std::vector<uint8_t>> packets;
    std::ifstream gif(argv[5], std::ios::binary);
    uint32_t header[3];
    while (gif.read(reinterpret_cast<char *>(header), sizeof(header)))
    {
        std::vector<uint8_t> p(header[2]);
        if (header[0] != 0x50464947 || !gif.read(reinterpret_cast<char *>(p.data()), p.size()))
            return 3;
        packets.push_back(std::move(p));
    }
    std::vector<uint8_t> systemVram(PS2_GS_VRAM_SIZE);
    uint8_t *vram = systemVram.data();
    if (gpu)
    {
        startGpuReplay(argv[2], 0x1002);
        vram = gpuReplayVram();
    }
    if (std::getenv("PS2X_PROFILE"))
        ps2x_prof::start(GetCurrentThread());
    double best = 1e30, total = 0.0;
    uint64_t hash = 0;
    for (int pass = 0; pass < passes; ++pass)
    {
        {
            GS gs; // fresh frontend and GS thread per pass
            gs.init(vram, PS2_GS_VRAM_SIZE);
            std::memcpy(vram, start.data(), start.size());
            const auto t0 = std::chrono::steady_clock::now();
            // claude-swmisc: PACE_US = the capture is fed in pieces of about 32 KB, spread evenly over that time
            static const double pace = std::getenv("PACE_US") ? std::atof(std::getenv("PACE_US")) : 0.0;
            size_t all = 0, sent = 0, piece = 0;
            for (const auto &p : packets)
                all += p.size();
            for (const auto &p : packets)
            {
                if (pace > 0.0 && piece >= 32768u)
                {
                    piece = 0;
                    const auto due = t0 + std::chrono::nanoseconds(static_cast<long long>(pace * 1000.0 * double(sent) / double(all)));
                    while (std::chrono::steady_clock::now() < due)
                        SwitchToThread();
                }
                gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
                sent += p.size();
                piece += p.size();
            }
            (void)gs.ReadVram(0u, 0u, 1u, 0u, 0u); // drains the GS thread
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            best = std::min(best, secs);
            total += secs;
            const uint64_t h = fnv(vram, PS2_GS_VRAM_SIZE);
            if (pass == 0)
                hash = h;
            else if (h != hash)
                std::printf("pass %d: VRAM hash %016llx differs from pass 0\n", pass, (unsigned long long)h);
        }
    }
    unsigned long long whole = 0, mine = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &whole);
    QueryThreadCycleTime(GetCurrentThread(), &mine);
    std::printf("others %.3f Gcyc ", double(whole - mine) / 1e9);
    std::printf("packets=%zu passes=%d best=%.3fs avg=%.3fs vram=%016llx\n", packets.size(), passes, best,
                total / passes, (unsigned long long)hash);
    if (argc > 6)
    {
        std::ofstream out(argv[6], std::ios::binary);
        out.write(reinterpret_cast<const char *>(vram), PS2_GS_VRAM_SIZE);
    }
    std::fflush(nullptr);
    if (gpu)
        stopGpuReplay();
    std::_Exit(0);
}
catch (const std::exception &e)
{
    std::fprintf(stderr, "%s\n", e.what());
    return 9;
}
