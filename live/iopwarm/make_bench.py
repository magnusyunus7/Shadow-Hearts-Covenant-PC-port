# make_bench.py: writes iopwarm.cpp. (1) Warm-cache timing of the IOP fast path on the sound
# driver's idle voice loop (0x81a00; code words read from the disc's SDRV_IOP.IRX at run time, not
# stored): old loop (iopfast::exec as in claude-iopret, extracted verbatim) against
# iopfast2::runPlain (iop_run2.h). (2) Differential fuzz of the two on random programs and states.
from pathlib import Path
src = Path('../claude-iopret/src/emulator/iop_emulator.cpp').read_text(encoding='utf-8')
a = src.index('        __forceinline bool exec(')
b = src.index('        inline bool sameState(', a)
body = src[a:b]
cpp = r'''#include <algorithm>
#include "core/iop_cpu.h"
#include "core/iop_memory.h"
#include "iop_run2.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <vector>
namespace iopfast {
''' + body + r'''
}
using ps2x::iop::detail::IopCpuState;
constexpr uint32_t kRam = ps2x::iop::detail::IopMemory::RamSize;

// The old fastBatch loop body (without iopscan's hook and the interrupt test), stopping where
// runPlain stops: returns instructions run and the stop reason.
static iopfast2::HookBits g_hooks;
static uint64_t runOld(IopCpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast, uint32_t &stop)
{
    uint64_t n = 0;
    stop = iopfast2::StopLimit;
    while (n < limit)
    {
        const uint32_t pc = cpu.pc;
        if (pc == 0x1FFFFF00u || pc == 0x1FFFFF04u) { stop = iopfast2::StopStep; break; }
        const uint32_t phys = pc & 0x1FFFFFFFu;
        if (phys >= kRam || (phys & 3u) != 0u) { stop = iopfast2::StopStep; break; }
        if (g_hooks.test(phys)) { stop = iopfast2::StopHook; break; }
        uint32_t ins;
        std::memcpy(&ins, ram + phys, 4);
        if (ins == 0x03E00008u)
        {
            uint32_t delay = 0x24000000u;
            if (phys + 8u <= kRam) std::memcpy(&delay, ram + phys + 4u, 4);
            if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u) { stop = iopfast2::StopStep; break; }
        }
        if (!iopfast::exec(cpu, ins, ram, owned)) { stop = iopfast2::StopStep; break; }
        ++n;
    }
    return n;
}

static uint32_t irxWord(const std::vector<uint8_t> &d, uint32_t addr)
{
    uint32_t phoff, off = 0, va = 0; uint16_t phentsize, phnum;
    std::memcpy(&phoff, &d[28], 4); std::memcpy(&phentsize, &d[42], 2); std::memcpy(&phnum, &d[44], 2);
    for (uint32_t i = 0; i < phnum; ++i) {
        uint32_t t; std::memcpy(&t, &d[phoff + i * phentsize], 4);
        if (t == 1) { std::memcpy(&off, &d[phoff + i * phentsize + 4], 4); std::memcpy(&va, &d[phoff + i * phentsize + 8], 4); break; }
    }
    uint32_t w; std::memcpy(&w, &d[off + (addr - 0x80400u - va)], 4); return w;
}

static bool same(const IopCpuState &a, const IopCpuState &b)
{
    return a.gpr == b.gpr && a.hi == b.hi && a.lo == b.lo && a.pc == b.pc && a.cop0 == b.cop0 &&
           a.pendingLoadReg == b.pendingLoadReg && a.pendingLoadValue == b.pendingLoadValue &&
           a.pendingLoad == b.pendingLoad && a.branchPending == b.branchPending && a.branchTarget == b.branchTarget &&
           a.stopped == b.stopped && a.yielded == b.yielded && a.exception == b.exception;
}

static const uint32_t kRegimm[4] = {0, 1, 16, 17};
static bool g_friendly = false;
static uint32_t randomInstruction(std::mt19937 &r)
{
    if (g_friendly)
    {
        static const uint8_t fops[] = {0, 0, 0, 0, 0, 0, 1, 2, 4, 5, 6, 7, 9, 9, 9, 9, 10, 11, 12, 13, 14, 15, 32, 33, 35, 35, 36, 37, 38, 40, 41, 43, 43, 42, 46, 34};
        static const uint8_t ffuncts[] = {0, 2, 3, 4, 6, 7, 16, 17, 18, 19, 24, 25, 26, 27, 33, 33, 35, 36, 37, 38, 39, 42, 43};
        const uint32_t op = fops[r() % sizeof(fops)];
        uint32_t w = (op << 26) | (r() & 0x03FFFFFFu);
        if (op == 0) w = (w & ~63u) | ffuncts[r() % sizeof(ffuncts)];
        if (op == 1) w = (w & ~(31u << 16)) | (kRegimm[r() % 4] << 16);
        if (op >= 1 && op <= 7) w = (w & 0xFFFF0000u) | (((r() % 64) - 32) & 0xFFFFu);
        if (op >= 32) w = (w & 0xFFFF0000u) | ((r() % 256) & 0xFFFCu); // small offsets off RAM-ish bases
        return w;
    }
    static const uint8_t ops[] = {0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 10, 11, 12, 13, 14, 15,
                                  32, 33, 34, 35, 35, 36, 37, 38, 40, 41, 42, 43, 43, 46, 16, 17, 18, 63};
    static const uint8_t functs[] = {0, 2, 3, 4, 6, 7, 8, 9, 16, 17, 18, 19, 24, 25, 26, 27, 32, 33, 33, 34, 35,
                                     36, 37, 38, 39, 42, 43, 12, 13, 1, 5};
    const uint32_t op = ops[r() % sizeof(ops)];
    uint32_t w = (op << 26) | (r() & 0x03FFFFFFu);
    if (op == 0) w = (w & ~63u) | functs[r() % sizeof(functs)];
    if (op == 1) w = (w & ~(31u << 16)) | ((r() % 3 == 0 ? (r() % 32) : kRegimm[r() % 4]) << 16);
    if (op >= 2 && op <= 7 && (r() & 1)) w = (w & 0xFFFF0000u) | ((r() % 64) - 32) & 0xFFFFu; // short branches
    if (r() % 64 == 0) w = 0x03E00008u;
    if (r() % 64 == 0) w = 0x24000000u | (r() & 0xFFFFu);
    return w;
}

static uint32_t randomValue(std::mt19937 &r)
{
    switch (r() % 6)
    {
    case 0: return r();
    case 1: return r() % kRam;
    case 2: return 0x80000000u | (r() % kRam);
    case 3: return 0xA0000000u | (r() % kRam);
    case 4: return (r() % kRam) & ~3u;
    default: return r() % 64;
    }
}

int main(int argc, char **argv)
{
    std::vector<uint8_t> ram(kRam), owned(kRam), ram2(kRam), owned2(kRam);
    if (argc > 1)
    {
        std::ifstream f(argv[1], std::ios::binary);
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
        for (uint32_t a = 0x819f8u; a < 0x81a7cu; a += 4) { uint32_t w = irxWord(d, a); std::memcpy(&ram[a], &w, 4); }
        const uint32_t jmp = (2u << 26) | (0x819f8u >> 2), nop = 0;
        std::memcpy(&ram[0x81a7c], &jmp, 4); std::memcpy(&ram[0x81a80], &nop, 4);
        for (uint32_t h : {0x82E4Cu, 0x82F14u, 0x81880u, 0x818F8u, 0x81970u, 0x819B8u, 0x81A00u, 0x81A94u, 0x8A624u, 0x8A9B8u})
            if (h != 0x81A00u) g_hooks.set(h); // the timed loop itself is 0x819f8..0x81a80
        double best[2] = {1e9, 1e9};
        for (int round = 0; round < 8; ++round)
            for (int which = 0; which < 2; ++which)
            {
                IopCpuState cpu{}; cpu.pc = 0x819f8u; cpu.gpr[16] = 0x1000u;
                const uint64_t N = 100000000ull;
                const auto t0 = std::chrono::steady_clock::now();
                uint32_t stop = 0;
                uint64_t n = 0;
                while (n < N)
                    n += which == 0 ? runOld(cpu, ram.data(), owned.data(), 4096, true, stop)
                                    : iopfast2::runPlain<false>(cpu, ram.data(), owned.data(), 4096, true, g_hooks, stop);
                const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::printf("%s: %.2f ns per instruction\n", which == 0 ? "old exec loop" : "runPlain     ", s * 1e9 / n);
                best[which] = std::min(best[which], s * 1e9 / n);
            }
        std::printf("best of 8: old exec loop %.2f ns, runPlain %.2f ns per instruction (%.2fx)\n", best[0], best[1], best[0] / best[1]);
    }
    // Differential fuzz.
    const int cases = argc > 2 ? std::atoi(argv[2]) : 20000;
    std::mt19937 r(12345);
    uint64_t total = 0, stops[3] = {}, bad = 0, undoBad = 0, undoTotal = 0;
    for (int c = 0; c < cases; ++c)
    {
        if (c % 200 == 0)
        {
            g_friendly = (c / 200) % 2 == 1;
            for (uint32_t a = 0; a < kRam; a += 4) { const uint32_t w = randomInstruction(r); std::memcpy(&ram[a], &w, 4); }
            for (uint32_t a = 0; a < kRam; ++a) owned[a] = static_cast<uint8_t>(r() & 1u);
            g_hooks = {};
            for (int h = 0; h < 2000; ++h) g_hooks.set((r() % kRam) & ~3u);
        }
        IopCpuState s{};
        for (int i = 1; i < 32; ++i) s.gpr[i] = randomValue(r);
        if (r() % 8 == 0) s.gpr[0] = r(); // exec clears r0 only after the first instruction reads it
        s.hi = r(); s.lo = r();
        s.pc = (r() % 16 == 0) ? (r() % 4 == 0 ? 0x1FFFFF00u : r()) : (((r() % kRam) & ~3u) | (r() % 4 == 0 ? 0x80000000u : 0u));
        s.branchPending = r() % 4 == 0; s.branchTarget = randomValue(r) & ~((r() & 1u) ? 3u : 0u);
        s.pendingLoad = r() % 3 == 0; s.pendingLoadReg = r() % 32; s.pendingLoadValue = r();
        s.exception = r() & 1u; s.yielded = r() & 1u;
        const uint64_t limit = 1 + r() % 3000;
        const bool retFast = r() % 4 != 0;
        if (g_friendly) for (int i = 1; i < 32; ++i) if (r() % 4 != 0) s.gpr[i] = 0x80000000u | ((r() % (kRam - 4096)) & ~3u);
        IopCpuState a = s, b = s;
        std::memcpy(ram2.data(), ram.data(), kRam); std::memcpy(owned2.data(), owned.data(), kRam);
        uint32_t sa = 0, sb = 0;
        if (c & 1)
        {
            // Undo log: run with it, rewind, the RAM must be as before; then run again below.
            static std::vector<iopfast2::UndoEntry> undo(8192);
            size_t undoCount = 0;
            IopCpuState t = s;
            uint32_t st = 0;
            iopfast2::runPlain<true>(t, ram2.data(), owned2.data(), limit, retFast, g_hooks, st, undo.data(), &undoCount);
            for (size_t i = undoCount; i-- > 0;)
            {
                std::memcpy(ram2.data() + undo[i].phys, undo[i].ram, 4);
                std::memcpy(owned2.data() + undo[i].phys, undo[i].owned, 4);
            }
            if (std::memcmp(ram.data(), ram2.data(), kRam) != 0 || std::memcmp(owned.data(), owned2.data(), kRam) != 0)
            {
                if (++undoBad <= 10) std::printf("UNDO MISMATCH case %d\n", c);
                std::memcpy(ram2.data(), ram.data(), kRam); std::memcpy(owned2.data(), owned.data(), kRam);
            }
            undoTotal += undoCount;
        }
        const uint64_t na = runOld(a, ram.data(), owned.data(), limit, retFast, sa);
        const uint64_t nb = iopfast2::runPlain<false>(b, ram2.data(), owned2.data(), limit, retFast, g_hooks, sb);
        const bool ok = na == nb && sa == sb && same(a, b) && std::memcmp(ram.data(), ram2.data(), kRam) == 0 &&
                        std::memcmp(owned.data(), owned2.data(), kRam) == 0;
        total += na; ++stops[sa];
        if (!ok && ++bad <= 10)
            std::printf("MISMATCH case %d: n %llu/%llu stop %u/%u pc %08x/%08x\n", c, (unsigned long long)na,
                        (unsigned long long)nb, sa, sb, a.pc, b.pc);
        if (!ok) { std::memcpy(ram2.data(), ram.data(), kRam); std::memcpy(owned2.data(), owned.data(), kRam); }
    }
    std::printf("fuzz: %d cases, %llu instructions, stops limit/step/hook %llu/%llu/%llu, %llu mismatches\n", cases,
                (unsigned long long)total, (unsigned long long)stops[0], (unsigned long long)stops[1],
                (unsigned long long)stops[2], (unsigned long long)bad);
    std::printf("undo log: %llu stores logged and rewound, %llu mismatches\n", (unsigned long long)undoTotal, (unsigned long long)undoBad);
    return bad != 0 || undoBad != 0;
}
'''
Path('iopwarm.cpp').write_text(cpp, encoding='utf-8')
print('wrote iopwarm.cpp')
