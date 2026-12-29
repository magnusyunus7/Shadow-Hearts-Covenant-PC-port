// replay_hook.cpp: only linked into the recording build (build_pgo4.py train). With PS2X_TRAIN_REPLAY=<capture.bin> the game draws that
// capture (picture memory + <capture.bin>.gif) before main() and ends, so the drawing code gets its counts from the captures (battles too),
// in the same profile as the counts from play. From claude-gstitle/gsbench.cpp.
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#pragma warning(disable : 4075)
#pragma init_seg(".CRT$XCY") // after all other start-up code
namespace
{
struct ReplayHook
{
    ReplayHook()
    {
        const char *f = std::getenv("PS2X_TRAIN_REPLAY");
        if (!f || !*f)
            return;
        std::vector<uint8_t> start(PS2_GS_VRAM_SIZE);
        std::ifstream vin(f, std::ios::binary);
        if (!vin.read(reinterpret_cast<char *>(start.data()), start.size()))
            std::_Exit(2);
        std::vector<std::vector<uint8_t>> packets;
        std::ifstream gif(std::string(f) + ".gif", std::ios::binary);
        uint32_t header[3];
        const char *m = std::getenv("PS2X_TRAIN_PACKETS"); // at most so many packets
        const size_t most = m && *m ? std::strtoull(m, nullptr, 0) : ~size_t{0};
        while (packets.size() < most && gif.read(reinterpret_cast<char *>(header), sizeof(header)))
        {
            std::vector<uint8_t> p(header[2]);
            if (header[0] != 0x50464947 || !gif.read(reinterpret_cast<char *>(p.data()), p.size()))
                std::_Exit(3);
            packets.push_back(std::move(p));
        }
        std::vector<uint8_t> vram(PS2_GS_VRAM_SIZE);
        {
            GS gs;
            gs.init(vram.data(), PS2_GS_VRAM_SIZE);
            std::memcpy(vram.data(), start.data(), start.size());
            for (const auto &p : packets)
                gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
            (void)gs.ReadVram(0u, 0u, 1u, 0u, 0u); // waits until everything is drawn
        }
        uint64_t h = 1469598103934665603ull;
        for (uint8_t b : vram)
            h = (h ^ b) * 1099511628211ull;
        std::fprintf(stderr, "[train-replay] packets=%zu vram=%016llx\n", packets.size(), static_cast<unsigned long long>(h));
        std::fflush(nullptr);
        std::_Exit(0);
    }
} g_replayHook;
} // namespace
