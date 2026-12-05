# patch_sndtimer.py: run once on a fresh copy of claude-audiodiag\src (the .orig files next to
# this script are the unpatched ones).
#  - iop_emulator.cpp: callFunction records whether the called guest function returned
#    (iop_call_diag.h), how many instructions it ran and where it stopped.
#  - iop_timrman.cpp: a timer callback that did not return (instruction budget used up, or it
#    yielded) no longer has its leftover v0 used as the next compare value / "stop" (0).
#    PS2X_IOP_TIMER_KEEP=0: old behaviour. The callback budget is PS2X_IOP_TIMER_BUDGET
#    (default 100000, as before). Logs "[iop-timer]" lines: every unfinished callback (first 50,
#    then every 1000th), every stop by a handler, and fires per timer every 10 s of IOP time.
#  - iop_intrman.cpp: logs interrupt handlers that did not return ("[iop-intr]").
from pathlib import Path

here = Path(__file__).resolve().parent
src = here / 'src' / 'emulator'


def patch(path, pairs):
    s = path.read_text()
    for old, new in pairs:
        assert s.count(old) == 1, (path.name, old)
        s = s.replace(old, new)
    path.write_text(s)
    print('patched', path)


(src / 'iop_call_diag.h').write_text('''#pragma once
// claude-sndtimer: outcome of the last IopEmulator::callFunction (IOP thread only).
#include <cstdint>

namespace ps2x::iop::detail
{
    inline bool g_lastCallReturned = true; // the function reached its return address
    inline bool g_lastCallYielded = false; // it blocked/yielded instead
    inline uint32_t g_lastCallPc = 0u;     // where it was when the call ended
    inline uint32_t g_lastCallInstructions = 0u;
}
''')

patch(src / 'iop_emulator.cpp', [
    ('''            cpu.gpr[31] = kCallReturnSentinel;
            runCpu(cpu, budget);
            return cpu.gpr[2];''',
     '''            cpu.gpr[31] = kCallReturnSentinel;
            const uint32_t used = runCpu(cpu, budget);
            g_lastCallReturned = cpu.stopped && cpu.pc == kCallReturnSentinel;
            g_lastCallYielded = cpu.yielded;
            g_lastCallPc = cpu.pc;
            g_lastCallInstructions = used;
            return cpu.gpr[2];'''),
])
s = (src / 'iop_emulator.cpp').read_text()
first_include = s.index('#include')
(src / 'iop_emulator.cpp').write_text(s[:first_include] + '#include "iop_call_diag.h"\n' + s[first_include:])

patch(src / 'imports' / 'iop_timrman.cpp', [
    ('''#include <algorithm>
#include <array>
#include <limits>''',
     '''#include "../iop_call_diag.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>'''),
    ('''        constexpr std::array<uint8_t, 6> kIrqs{4u, 5u, 6u, 14u, 15u, 16u};''',
     '''        constexpr std::array<uint8_t, 6> kIrqs{4u, 5u, 6u, 14u, 15u, 16u};

        // claude-sndtimer
        const bool kKeepUnfinished = !(std::getenv("PS2X_IOP_TIMER_KEEP") && std::getenv("PS2X_IOP_TIMER_KEEP")[0] == '0');
        const uint32_t kCallbackBudget = []
        {
            const char *v = std::getenv("PS2X_IOP_TIMER_BUDGET");
            const unsigned long n = v ? std::strtoul(v, nullptr, 0) : 0ul;
            return n ? static_cast<uint32_t>(n) : 100000u;
        }();
        uint64_t g_fires[6] = {}, g_unfinished = 0u, g_reportCycle = 0u;'''),
    ('''                                                                                  callback.gp,
                                                                                  100000u)
                                        : 0u;
            if (!timer.running)
                continue;
            if (result == 0u)
            {
                stop(timer, currentCycle);
                continue;
            }''',
     '''                                                                                  callback.gp,
                                                                                  kCallbackBudget)
                                        : 0u;
            const size_t index = static_cast<size_t>(&timer - m_timers.data());
            ++g_fires[index];
            const bool returned = callback.function == 0u || g_lastCallReturned;
            if (!returned)
            {
                ++g_unfinished;
                if (g_unfinished <= 50u || g_unfinished % 1000u == 0u)
                    std::fprintf(stderr, "[iop-timer] #%llu timer %zu handler 0x%x did not return (%s after %u instructions, pc=0x%x, v0=0x%x)%s\\n",
                                 static_cast<unsigned long long>(g_unfinished), index, callback.function,
                                 g_lastCallYielded ? "yielded" : "budget used up", g_lastCallInstructions, g_lastCallPc, result,
                                 kKeepUnfinished ? ": timer kept" : "");
            }
            if (!timer.running)
                continue;
            if (!returned && kKeepUnfinished)
            {
                // Rearm with the compare value it had; v0 is not a return value here.
                timer.counterBase = 0u;
                timer.counterBaseCycle = currentCycle;
                schedule(timer, currentCycle);
                continue;
            }
            if (result == 0u)
            {
                std::fprintf(stderr, "[iop-timer] timer %zu stopped: handler 0x%x %s 0 (%u instructions, pc=0x%x)\\n", index,
                             callback.function, returned ? "returned" : "left v0 =", g_lastCallInstructions, g_lastCallPc);
                stop(timer, currentCycle);
                continue;
            }'''),
    ('''    void IopTimrman::reset() noexcept''',
     '''    void sndtimerReport(uint64_t currentCycle, const bool *running, const uint32_t *compare);

    void IopTimrman::reset() noexcept'''),
    ('''    uint64_t IopTimrman::nextEventCycle(uint64_t fallback) const noexcept''',
     '''    void sndtimerReport(uint64_t currentCycle, const bool *running, const uint32_t *compare)
    {
        if (currentCycle - g_reportCycle < 368'640'000ull)
            return;
        g_reportCycle = currentCycle;
        std::fprintf(stderr, "[iop-timer] 10s: fires %llu/%llu/%llu/%llu/%llu/%llu running %d%d%d%d%d%d compare %x/%x/%x/%x/%x/%x unfinished %llu\\n",
                     static_cast<unsigned long long>(g_fires[0]), static_cast<unsigned long long>(g_fires[1]),
                     static_cast<unsigned long long>(g_fires[2]), static_cast<unsigned long long>(g_fires[3]),
                     static_cast<unsigned long long>(g_fires[4]), static_cast<unsigned long long>(g_fires[5]),
                     running[0], running[1], running[2], running[3], running[4], running[5],
                     compare[0], compare[1], compare[2], compare[3], compare[4], compare[5],
                     static_cast<unsigned long long>(g_unfinished));
        for (uint64_t &f : g_fires)
            f = 0u;
    }

    uint64_t IopTimrman::nextEventCycle(uint64_t fallback) const noexcept'''),
    ('''        } guard{m_servicing};
''',
     '''        } guard{m_servicing};

        {
            bool running[6];
            uint32_t compare[6];
            for (size_t i = 0u; i < 6u; ++i)
            {
                running[i] = m_timers[i].running;
                compare[i] = m_timers[i].compare;
            }
            sndtimerReport(currentCycle, running, compare);
        }
'''),
])

patch(src / 'imports' / 'iop_intrman.cpp', [
    ('''        (void)executor.executeGuestFunctionWithBudget(handler->second.function,
                                                      handler->second.argument,
                                                      0u,
                                                      0u,
                                                      0u,
                                                      handler->second.gp,
                                                      100000u);
        return true;''',
     '''        (void)executor.executeGuestFunctionWithBudget(handler->second.function,
                                                      handler->second.argument,
                                                      0u,
                                                      0u,
                                                      0u,
                                                      handler->second.gp,
                                                      100000u);
        // claude-sndtimer: report handlers that did not return.
        static uint64_t unfinished = 0u;
        if (!g_lastCallReturned && (++unfinished <= 50u || unfinished % 1000u == 0u))
            std::fprintf(stderr, "[iop-intr] #%llu irq %d handler 0x%x did not return (%s after %u instructions, pc=0x%x)\\n",
                         static_cast<unsigned long long>(unfinished), irq, handler->second.function,
                         g_lastCallYielded ? "yielded" : "budget used up", g_lastCallInstructions, g_lastCallPc);
        return true;'''),
])
s = (src / 'imports' / 'iop_intrman.cpp').read_text()
first_include = s.index('#include')
end = s.index('\n', first_include) + 1
(src / 'imports' / 'iop_intrman.cpp').write_text(s[:end] + '#include "../iop_call_diag.h"\n#include <cstdio>\n' + s[end:])
