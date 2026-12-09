// study_main.cpp <capture.bin> [list]: how much does each VU1 program run depend on the run before it?
//
// A capture holds one record per MSCAL: the VU1 registers and the whole 16 KiB of data memory at
// program start, plus the GS packets the run sent. For each pair of neighbouring records A, B this
// runs A (to learn what it wrote), then B three more times from "stale" inputs, as a second VU1
// thread would see them if B started while A was still running:
//   regs  : B with A's starting registers (memory as B really started)
//   mem   : B with A's memory writes undone (registers as B really started; VIF writes kept)
//   both  : both of the above
// and compares GS packets, memory writes and end registers with B's real run. Registers or bytes the
// stale run did not touch are put back to B's real starting values before comparing, so only values
// B actually computed count.
#include "MiniTest.h"
#include "runtime/ps2_vu1.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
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
};

struct Result
{
    VU1State state{};
    std::vector<uint8_t> data;
    uint64_t kicks = 0;
    uint32_t packets = 0;
};

static PS2Memory *g_mem;
static GS *g_gs;
static VU1Interpreter *g_vu;
static uint64_t *g_kickHash;
static uint32_t *g_packets;
static const std::vector<uint8_t> *g_loadedCode;

static Result runOne(const std::vector<uint8_t> &code, const std::vector<uint8_t> &data, const VU1State &init)
{
    if (g_loadedCode != &code)
    {
        std::memcpy(g_mem->getVU1Code(), code.data(), code.size());
        g_mem->markVU1CodeModified();
        g_loadedCode = &code;
    }
    std::memcpy(g_mem->getVU1Data(), data.data(), data.size());
    g_vu->state() = init;
    Result r;
    r.kicks = 14695981039346656037ull;
    g_kickHash = &r.kicks;
    g_packets = &r.packets;
    g_vu->execute(g_mem->getVU1Code(), static_cast<uint32_t>(code.size()), g_mem->getVU1Data(),
                  static_cast<uint32_t>(data.size()), *g_gs, g_mem, init.pc, init.top, init.itop, 65536);
    g_kickHash = nullptr;
    r.state = g_vu->state();
    r.data.assign(g_mem->getVU1Data(), g_mem->getVU1Data() + data.size());
    return r;
}

// Register groups compared (name, offset, size).
struct Field { const char *name; size_t off; size_t size; };
static std::vector<Field> fields()
{
    std::vector<Field> f;
    static char names[48][8];
    for (int r = 0; r < 32; ++r)
    {
        std::snprintf(names[r], 8, "vf%d", r);
        f.push_back({names[r], offsetof(VU1State, vf) + r * 16u, 16u});
    }
    for (int r = 0; r < 16; ++r)
    {
        std::snprintf(names[32 + r], 8, "vi%d", r);
        f.push_back({names[32 + r], offsetof(VU1State, vi) + r * 4u, 4u});
    }
    f.push_back({"acc", offsetof(VU1State, acc), 16u});
    f.push_back({"q", offsetof(VU1State, q), 4u});
    f.push_back({"p", offsetof(VU1State, p), 4u});
    f.push_back({"i", offsetof(VU1State, i), 4u});
    f.push_back({"r", offsetof(VU1State, r), 4u});
    f.push_back({"mac", offsetof(VU1State, mac), 4u});
    f.push_back({"clip", offsetof(VU1State, clip), 4u});
    f.push_back({"status", offsetof(VU1State, status), 4u});
    return f;
}

static const uint8_t *fp(const VU1State &s, const Field &f) { return reinterpret_cast<const uint8_t *>(&s) + f.off; }
static uint8_t *fp(VU1State &s, const Field &f) { return reinterpret_cast<uint8_t *>(&s) + f.off; }

// Differences between B's real run and a stale run, as a short text ("" = none).
static std::string compare(const Result &real, Result stale, const VU1State &staleInit, const VU1State &realInit,
                           const std::vector<uint8_t> &staleData, const std::vector<uint8_t> &realData)
{
    static const std::vector<Field> fs = fields();
    std::string out;
    for (const Field &f : fs)
    {
        // Untouched by the stale run (still its stale start value): count it as B's real start value.
        if (std::memcmp(fp(stale.state, f), fp(staleInit, f), f.size) == 0)
            std::memcpy(fp(stale.state, f), fp(realInit, f), f.size);
        if (std::memcmp(fp(stale.state, f), fp(real.state, f), f.size) != 0)
            out += std::string(" ") + f.name;
    }
    size_t firstBad = SIZE_MAX, bad = 0;
    for (size_t j = 0; j < stale.data.size(); ++j)
    {
        if (stale.data[j] == staleData[j])
            stale.data[j] = realData[j];
        if (stale.data[j] != real.data[j])
        {
            if (firstBad == SIZE_MAX)
                firstBad = j;
            ++bad;
        }
    }
    if (bad)
    {
        char t[48];
        std::snprintf(t, sizeof(t), " data@%04zx(%zu)", firstBad, bad);
        out += t;
    }
    if (stale.kicks != real.kicks || stale.packets != real.packets)
        out += " gif";
    return out;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 1;
    const bool list = argc > 2;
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
        std::vector<uint8_t> packet(header[4]);
        file.read(reinterpret_cast<char *>(&capture.initial), sizeof(VU1State));
        file.seekg(sizeof(VU1State), std::ios::cur);
        file.read(reinterpret_cast<char *>(capture.code.data()), capture.code.size());
        file.read(reinterpret_cast<char *>(capture.data.data()), capture.data.size());
        file.read(reinterpret_cast<char *>(packet.data()), packet.size());
        if (!file)
            return 2;
        records.push_back(std::move(capture));
    }

    PS2Memory mem;
    if (!mem.initialize())
        return 4;
    GS gs;
    gs.init(mem.getGSVRAM(), PS2_GS_VRAM_SIZE, &mem.gs());
    VU1Interpreter vu;
    g_mem = &mem;
    g_gs = &gs;
    g_vu = &vu;
    mem.setGifPacketCallback([&](const uint8_t *data, uint32_t len)
    {
        if (!g_kickHash)
            return;
        ++*g_packets;
        uint64_t h = *g_kickHash;
        for (uint32_t i = 0; i < len; ++i)
        {
            h ^= data[i];
            h *= 1099511628211ull;
        }
        *g_kickHash = h;
    });

    static const std::vector<Field> fs = fields();
    struct PairStats { unsigned n = 0, consecutive = 0, regs = 0, mem = 0, both = 0, gif = 0; std::map<std::string, unsigned> why; };
    std::map<std::pair<uint32_t, uint32_t>, PairStats> stats;
    unsigned total = 0, consecutive = 0, depBoth = 0, depRegs = 0, depMem = 0, depGif = 0, codeChanges = 0;
    for (size_t k = 0; k + 1 < records.size(); ++k)
    {
        const Capture &A = records[k];
        const Capture &B = records[k + 1];
        const Result a = runOne(A.code, A.data, A.initial);
        // Neighbours in the capture are neighbours in the game if B starts with A's end registers.
        bool cons = true;
        for (const Field &f : fs)
            if (std::memcmp(fp(a.state, f), fp(B.initial, f), f.size) != 0)
                cons = false;
        const Result real = runOne(B.code, B.data, B.initial);

        VU1State staleInit = A.initial;
        staleInit.pc = B.initial.pc;
        staleInit.top = B.initial.top;
        staleInit.itop = B.initial.itop;
        staleInit.cycles = B.initial.cycles;
        std::vector<uint8_t> staleData = B.data;
        for (size_t j = 0; j < staleData.size(); ++j)
            if (a.data[j] != A.data[j] && B.data[j] == a.data[j])
                staleData[j] = A.data[j];

        const std::string dRegs = compare(real, runOne(B.code, B.data, staleInit), staleInit, B.initial, B.data, B.data);
        const std::string dMem = compare(real, runOne(B.code, staleData, B.initial), B.initial, B.initial, staleData, B.data);
        const std::string dBoth = compare(real, runOne(B.code, staleData, staleInit), staleInit, B.initial, staleData, B.data);

        ++total;
        codeChanges += A.code != B.code;
        consecutive += cons;
        depRegs += !dRegs.empty();
        depMem += !dMem.empty();
        depBoth += !dBoth.empty();
        depGif += dBoth.find("gif") != std::string::npos;
        PairStats &ps = stats[{A.initial.pc, B.initial.pc}];
        ++ps.n;
        ps.consecutive += cons;
        ps.regs += !dRegs.empty();
        ps.mem += !dMem.empty();
        ps.both += !dBoth.empty();
        ps.gif += dBoth.find("gif") != std::string::npos;
        if (!dBoth.empty())
            ++ps.why[dBoth];
        if (list)
            std::printf("%4zu %04x->%04x cons=%d regs:[%s] mem:[%s] both:[%s]\n", k, A.initial.pc, B.initial.pc, cons,
                        dRegs.c_str(), dMem.c_str(), dBoth.c_str());
    }
    std::printf("pairs=%u consecutive=%u code-changes=%u  dependent: regs=%u mem=%u both=%u (gif differs %u)\n", total,
                consecutive, codeChanges, depRegs, depMem, depBoth, depGif);
    for (const auto &[key, ps] : stats)
    {
        std::printf("  %04x->%04x n=%u cons=%u dep regs=%u mem=%u both=%u gif=%u\n", key.first, key.second, ps.n,
                    ps.consecutive, ps.regs, ps.mem, ps.both, ps.gif);
        unsigned shown = 0;
        for (const auto &[why, n] : ps.why)
            if (shown++ < 4)
                std::printf("      %u x%s\n", n, why.c_str());
    }
    std::fflush(nullptr);
    std::_Exit(0);
}
