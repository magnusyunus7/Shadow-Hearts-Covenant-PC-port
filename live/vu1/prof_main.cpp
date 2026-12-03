#include "MiniTest.h"
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"

// Sampling profiler: a second thread suspends the main thread every ~200us,
// records RIP, and at the end prints the hottest functions and source lines.
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <algorithm>

namespace prof
{
    std::atomic<bool> stop{false};
    std::vector<DWORD64> samples;
    std::thread sampler;

    void start()
    {
        HANDLE target = nullptr;
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target,
                        THREAD_ALL_ACCESS, FALSE, 0);
        samples.reserve(1 << 20);
        sampler = std::thread([target]
        {
            timeBeginPeriod(1);
            while (!stop.load())
            {
                if (SuspendThread(target) != (DWORD)-1)
                {
                    CONTEXT ctx{};
                    ctx.ContextFlags = CONTEXT_CONTROL;
                    if (GetThreadContext(target, &ctx))
                        samples.push_back(ctx.Rip);
                    ResumeThread(target);
                }
                for (volatile int spin = 0; spin < 20000; ++spin) {}
            }
        });
    }

    void report()
    {
        stop = true;
        sampler.join();
        HANDLE process = GetCurrentProcess();
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, nullptr, TRUE);
        std::map<std::string, size_t> byFunction, byLine;
        for (DWORD64 rip : samples)
        {
            alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256]{};
            auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            std::string name = SymFromAddr(process, rip, &displacement, symbol) ? symbol->Name : "?";
            ++byFunction[name];
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisp = 0;
            if (SymGetLineFromAddr64(process, rip, &lineDisp, &line))
            {
                std::string file = line.FileName;
                file = file.substr(file.find_last_of("\\/") + 1);
                ++byLine[file + ":" + std::to_string(line.LineNumber)];
            }
        }
        auto print = [](const char *title, const std::map<std::string, size_t> &counts, size_t total, size_t limit)
        {
            std::vector<std::pair<size_t, std::string>> sorted;
            for (const auto &[key, count] : counts)
                sorted.emplace_back(count, key);
            std::sort(sorted.rbegin(), sorted.rend());
            std::printf("== %s (%zu samples)\n", title, total);
            for (size_t i = 0; i < std::min(limit, sorted.size()); ++i)
                std::printf("%6.2f%%  %s\n", 100.0 * sorted[i].first / total, sorted[i].second.c_str());
        };
        print("functions", byFunction, samples.size(), 2000);
        print("lines", byLine, samples.size(), 400);
    }
}

#include <chrono>
#include <cstdio>
#include <fstream>
#include <vector>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};

void register_ps2_vu1_tests();

struct Capture
{
    VU1State initial{};
    std::vector<uint8_t> code;
    std::vector<uint8_t> data;
    std::vector<uint8_t> packet;
};

int main(int argc, char **argv)
{
    if (argc == 1)
    {
        register_ps2_vu1_tests();
        const int result = MiniTest::Run();
        std::fflush(nullptr);
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(result);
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
    prof::start();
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
    prof::report();
    std::fflush(nullptr);
    std::_Exit(packets == 0 ? 5 : 0);
}


