// gsreplay (claude-capture): replays one GIF packet file onto one VRAM snapshot through the
// live threaded GS frontend and writes the resulting VRAM. Based on gsbench.
// usage: gsreplay <cpu|amd> <sprite.spv> <in.vram> <in.gif> <out.vram>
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


int main(int argc, char **argv)
try
{
    if (argc < 6)
    {
        std::fprintf(stderr, "usage: gsreplay <cpu|amd> <sprite.spv> <in.vram> <in.gif> <out.vram>\n");
        return 1;
    }
    const bool gpu = std::string(argv[1]) == "amd";
    _putenv_s("PS2X_GS_THREAD", "1");
    if (!std::getenv("PS2X_GS_WORKERS"))
        _putenv_s("PS2X_GS_WORKERS", "8");
    std::vector<uint8_t> start(PS2_GS_VRAM_SIZE);
    std::ifstream vin(argv[3], std::ios::binary);
    if (!vin.read(reinterpret_cast<char *>(start.data()), start.size()))
        return 2;
    std::vector<std::vector<uint8_t>> packets;
    std::ifstream gif(argv[4], std::ios::binary);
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
    ps2x_prof::start(GetCurrentThread());
    GS gs;
    gs.init(vram, PS2_GS_VRAM_SIZE);
    std::memcpy(vram, start.data(), start.size());
    for (const auto &p : packets)
        gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
    (void)gs.ReadVram(0u, 0u, 1u, 0u, 0u); // drains the GS thread
    std::ofstream out(argv[5], std::ios::binary);
    out.write(reinterpret_cast<const char *>(vram), PS2_GS_VRAM_SIZE);
    out.close();
    std::printf("replayed %zu packets\n", packets.size());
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
