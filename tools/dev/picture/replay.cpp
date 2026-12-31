// replay: draws a captured frame again (video memory + GIF packets of an F9 capture) with the drawing code of this checkout, without the game.
// usage: replay <cpu|amd|nvidia|intel> <passes> <capture.bin> [out.vram]        needs <capture.bin> (4 MB) and <capture.bin>.gif
// One line: packets, best and mean time, and "vram=<hash>:<passes>" for every different final video memory. More than one hash = the
// result depends on the order the threads worked in, a mistake. REPLAY_REF=<hash>: stops at the first pass that gives another one.
// Settings as in the launcher unless set: PS2X_GS_WORKERS (8), PS2X_GS_QUEUE, PS2X_GS_BAND_SHIFT ... Build: py tools/dev/testbuild.py replay
#include "stubs.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char **argv)
try
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: replay <cpu|amd|nvidia|intel> <passes> <capture.bin> [out.vram]\n");
        return 1;
    }
    launcherSettings();
    const int passes = std::max(1, std::atoi(argv[2]));
    const char *refText = std::getenv("REPLAY_REF");
    const uint64_t ref = refText ? std::strtoull(refText, nullptr, 16) : 0u;
    std::vector<uint8_t> start(PS2_GS_VRAM_SIZE);
    std::ifstream vin(argv[3], std::ios::binary);
    if (!vin.read(reinterpret_cast<char *>(start.data()), start.size()))
    {
        std::fprintf(stderr, "%s: not a capture (4 MB of video memory)\n", argv[3]);
        return 2;
    }
    const auto packets = readPackets(std::string(argv[3]) + ".gif");
    std::vector<uint8_t> own(PS2_GS_VRAM_SIZE);
    uint8_t *vram = startGpu(argv[1]);
    if (!vram)
        vram = own.data();
    if (std::getenv("PS2X_PROFILE"))
        ps2x_prof::start(GetCurrentThread());
    std::vector<std::pair<uint64_t, int>> seen;
    double best = 1e30, total = 0.0;
    int done = 0;
    for (; done < passes; ++done)
    {
        GS gs; // a new front end and drawing threads for every pass
        gs.init(vram, PS2_GS_VRAM_SIZE);
        std::memcpy(vram, start.data(), start.size());
        const auto t0 = std::chrono::steady_clock::now();
        for (const auto &p : packets)
            gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
        (void)gs.ReadVram(0u, 0u, 1u, 0u, 0u); // waits until everything is drawn
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        best = std::min(best, secs);
        total += secs;
        const uint64_t h = fnv(vram, PS2_GS_VRAM_SIZE);
        const auto it = std::find_if(seen.begin(), seen.end(), [&](const auto &x) { return x.first == h; });
        if (it != seen.end())
            ++it->second;
        else
        {
            seen.push_back({h, 1});
            if (argc > 4)
            {
                std::ofstream out(seen.size() == 1u ? std::string(argv[4]) : std::string(argv[4]) + "." + std::to_string(seen.size()), std::ios::binary);
                out.write(reinterpret_cast<const char *>(vram), PS2_GS_VRAM_SIZE);
            }
        }
        if (ref && h != ref)
        {
            ++done;
            break;
        }
    }
    std::printf("packets=%zu passes=%d best=%.4fs mean=%.4fs", packets.size(), done, best, total / done);
    for (const auto &x : seen)
        std::printf(" vram=%016llx:%d", static_cast<unsigned long long>(x.first), x.second);
    std::printf("\n");
    std::fflush(nullptr);
    if (usingGpuReplay())
        stopGpuReplay();
    std::_Exit(seen.size() > 1u ? 4 : 0);
}
catch (const std::exception &e)
{
    std::fprintf(stderr, "%s\n", e.what());
    return 9;
}
