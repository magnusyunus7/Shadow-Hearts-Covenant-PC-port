// claude-iopaot: runs the game's sound driver from code translated ahead of time (iop_gen.py) and the
// rest in iopfast2::runPlain. iopaot::run is a drop-in for runPlain: same registers, RAM, instruction
// count and stop reason.
#pragma once
#include <cstddef>
#include <cstdint>
#include "core/iop_cpu.h"
#include "iop_run2.h"

namespace iopaot
{
    struct Ctx
    {
        ps2x::iop::detail::IopCpuState *cpu;
        uint32_t *g;
        uint8_t *ram, *owned;
        uint64_t n, limit;
        uint32_t st; // 0 = go on at pc, 1 = step() has to run the instruction at pc, 2 = the interpreter has to run it
        iopfast2::UndoEntry *undo;
        size_t *undoCount;
    };
    using Fn = void (*)(Ctx &);
    struct Entry
    {
        uint32_t pc, function;
    };
    extern const Entry kEntries[];
    extern const uint32_t kEntryCount, kFunctionCount;
    extern const Fn kFunctions[][2];

    inline uint16_t g_table[(2u << 20) / 4u] = {}; // IOP RAM word -> function index + 1
    inline iopfast2::HookBits g_stops;             // the caller's hooks and every entry
    inline uint64_t g_inCode = 0, g_inInterpreter = 0;

    inline void init(const iopfast2::HookBits &hooks)
    {
        g_stops = hooks;
        for (uint32_t i = 0; i < kEntryCount; ++i)
            if (!hooks.test(kEntries[i].pc))
            {
                g_table[kEntries[i].pc >> 2] = static_cast<uint16_t>(kEntries[i].function + 1u);
                g_stops.set(kEntries[i].pc);
            }
    }

    template <bool Log, class Cpu>
    inline uint64_t run(Cpu &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, const iopfast2::HookBits &hooks, uint32_t &stop,
                        iopfast2::UndoEntry *undo = nullptr, size_t *undoCount = nullptr)
    {
        Ctx c{&cpu, cpu.gpr.data(), ram, owned, 0u, limit, 0u, undo, undoCount};
        uint64_t interpreted = 0;
        stop = iopfast2::StopLimit;
        while (c.n < limit)
        {
            const uint32_t pc = cpu.pc;
            const bool low = pc < (2u << 20); // the translated code is for these addresses only
            bool single = cpu.branchPending || cpu.pendingLoad;
            if (!single && low && (pc & 3u) == 0u)
            {
                if (const uint32_t f = g_table[pc >> 2])
                {
                    c.st = 0u;
                    const uint64_t before = c.n;
                    kFunctions[f - 1u][Log ? 1 : 0](c);
                    if (c.n != before)
                    {
                        cpu.exception = false;
                        cpu.yielded = false;
                    }
                    if (c.st == 1u)
                    {
                        stop = iopfast2::StopStep;
                        break;
                    }
                    if (c.st == 0u || c.n != before)
                        continue;
                    single = true;
                }
            }
            uint32_t s = 0u;
            const uint64_t k = iopfast2::runPlain<Log>(cpu, ram, owned, single ? 1u : limit - c.n, true, single || !low ? hooks : g_stops, s, undo, undoCount);
            c.n += k;
            interpreted += k;
            if (s == iopfast2::StopStep || (s == iopfast2::StopHook && hooks.test(cpu.pc & 0x1FFFFFu)))
            {
                stop = s;
                break;
            }
        }
        g_inInterpreter += interpreted;
        g_inCode += c.n - interpreted;
        return c.n;
    }
}
