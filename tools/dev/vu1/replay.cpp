// vu1-replay <capture> [passes]: runs the VU1 programs of a capture (F6 with PS2X_VU1_KEY_SAMPLE=<file>) and prints how many gave the same GIF packets as in
// the game, a hash of all packets and one of registers and memory. PS2X_VU1_AOT=0 = interpreter. A third argument: finds the program again before every run.
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
uint32_t g_ps2xFrameNo = 0u; // Kernel/Stubs/GS.cpp has it in the game
std::atomic<bool> g_ps2xAutoDumpRequest{false}; // ps2_runtime.cpp has it

struct Capture
{
    VU1State initial{};
    std::vector<uint8_t> code;
    std::vector<uint8_t> data;
    std::vector<uint8_t> packet;
};

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: vu1-replay <capture> [passes]\n");
        return 1;
    }

    std::ifstream file(argv[1], std::ios::binary);
    std::vector<Capture> records;
    uint32_t header[9];
    while (file.read(reinterpret_cast<char *>(header), sizeof(header)))
    {
        if (header[0] != 0x31435556u || header[5] != sizeof(VU1State))
            return 1;
        Capture capture;
        capture.code.resize(header[2]);
        capture.data.resize(header[3]);
        capture.packet.resize(header[4]);
        file.read(reinterpret_cast<char *>(&capture.initial), sizeof(VU1State));
        file.seekg(sizeof(VU1State), std::ios::cur);
        file.read(reinterpret_cast<char *>(capture.code.data()), capture.code.size());
        file.read(reinterpret_cast<char *>(capture.data.data()), capture.data.size());
        file.read(reinterpret_cast<char *>(capture.packet.data()), capture.packet.size());
        if (!file)
            return 2;
        records.push_back(std::move(capture));
    }
    if (records.empty())
        return 3;

    PS2Memory mem;
    if (!mem.initialize())
        return 4;
    GS gs;
    gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs());
    VU1Interpreter vu;
    uint64_t checksum = 14695981039346656037ull;
    uint64_t packets = 0;
    uint64_t machineHash = 14695981039346656037ull;
    uint32_t matched = 0;
    uint64_t totalCycles = 0;
    const std::vector<uint8_t> *expected = nullptr;
    bool same = false;
    mem.setGifPacketCallback([&](const uint8_t *data, uint32_t len)
    {
        ++packets;
        for (uint32_t i = 0; i < len; ++i)
        {
            checksum ^= data[i];
            checksum *= 1099511628211ull;
        }
        same |= expected->size() == len && std::memcmp(expected->data(), data, len) == 0;
    });

    const unsigned rounds = argc > 2 ? static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)) : 60;
    const Capture *previousCode = nullptr;
    const auto started = std::chrono::steady_clock::now();
    for (unsigned pass = 0; pass < rounds; ++pass)
    {
        for (Capture &capture : records)
        {
            if (!previousCode || capture.code != previousCode->code)
            {
                std::memcpy(mem.getVU1Code(), capture.code.data(), capture.code.size());
                mem.markVU1CodeModified();
                previousCode = &capture;
            }
            if (argc > 3)
                mem.markVU1CodeModified();
            std::memcpy(mem.getVU1Data(), capture.data.data(), capture.data.size());
            vu.state() = capture.initial;
            expected = &capture.packet;
            same = false;
            vu.execute(mem.getVU1Code(), static_cast<uint32_t>(capture.code.size()),
                       mem.getVU1Data(), static_cast<uint32_t>(capture.data.size()), gs, &mem,
                       capture.initial.pc, capture.initial.top, capture.initial.itop, 65536);
            if (pass == 0)
            {
                if (same)
                    ++matched;
                auto hashBytes = [&](const void *data, size_t size)
                {
                    const auto *bytes = static_cast<const uint8_t *>(data);
                    for (size_t i = 0; i < size; ++i)
                    {
                        machineHash ^= bytes[i];
                        machineHash *= 1099511628211ull;
                    }
                };
                const auto &state = vu.state();
                hashBytes(state.vf, sizeof(state.vf));
                hashBytes(state.vi, sizeof(state.vi));
                hashBytes(state.acc, sizeof(state.acc));
                hashBytes(&state.q, sizeof(state.q));
                hashBytes(&state.p, sizeof(state.p));
                hashBytes(&state.i, sizeof(state.i));
                hashBytes(&state.r, sizeof(state.r));
                hashBytes(&state.mac, sizeof(state.mac));
                hashBytes(&state.clip, sizeof(state.clip));
                hashBytes(&state.status, sizeof(state.status));
                hashBytes(&state.pc, sizeof(state.pc));
                hashBytes(mem.getVU1Data(), capture.data.size());
            }
            totalCycles += vu.state().cycles;
        }
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("records=%zu matched=%u packets=%llu cycles=%llu checksum=%016llx machine=%016llx seconds=%.3f\n",
                records.size(), matched, packets, totalCycles, checksum, machineHash, elapsed);
    std::fflush(nullptr);
    std::_Exit(packets == 0 ? 5 : 0);
}
