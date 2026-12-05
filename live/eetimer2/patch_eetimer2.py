# patch_eetimer2.py: writes PS2_MEMORY.cpp = claude-gsfront's PS2_MEMORY.cpp with a faster,
# exact per-checkpoint EE timer update (PS2Memory::advanceEeTimers, ~10% of the game thread):
#  - The GIF_STAT FQC clear no longer looks up 0x10003020 in the I/O register hash map on every
#    call (a long bucket chain); the element's address is cached (unordered_map elements never
#    move; the map is only cleared at reset, which drops the cache) and the bits are only
#    written when set.
#  - Timers clocked by BUSCLK, BUSCLK/16 or BUSCLK/256 tick once every 2, 32 or 512 EE cycles,
#    so their tick count is (cycles + carried cycles) >> 1/5/9 instead of two 128-bit
#    multiply/divide chains. The carried cycles are kept in the same clockRemainder form
#    (k * clock rate) as before, so the counts, remainders and interrupts are identical.
#    H-BLANK timers keep the old arithmetic.
# PS2X_EE_TIMER_FAST=0 = the old code.
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-gsfront' / 'PS2_MEMORY.cpp').read_text()


def rep(old, new, count=1):
    global s
    assert s.count(old) == count, (s.count(old), old[:80])
    s = s.replace(old, new)


rep('''    bool g_eeTimerFlushing = false;
    bool g_gifFqcClearPending = false;
}''', '''    bool g_eeTimerFlushing = false;
    bool g_gifFqcClearPending = false;

    // claude-eetimer2
    bool eeTimerFastOn()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_EE_TIMER_FAST");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[ee-timer] fast update %s<NL>", enabled ? "on" : "off (PS2X_EE_TIMER_FAST=0)");
            return enabled;
        }();
        return on;
    }
}''')

# The GIF_STAT cache is used by the reset code too, so declare it before everything else.
rep('''#include "ThreadNaming.h"
''', '''#include "ThreadNaming.h"

namespace
{
    // claude-eetimer2
    uint32_t *g_gifStatPtr = nullptr;      // &m_ioRegisters[GIF_STAT] once it exists
    size_t g_gifStatMissSize = ~size_t(0); // map size at the last failed lookup
}
''')

# Reset drops the cached element pointer.
rep('''        // Initialize I/O registers
        m_ioRegisters.clear();''', '''        // Initialize I/O registers
        m_ioRegisters.clear();
        g_gifStatPtr = nullptr;
        g_gifStatMissSize = ~size_t(0);''')

rep('''    if (!g_eeTimerFlushing)
    {
        auto gifStatIt = m_ioRegisters.find(kGifStat);
        if (gifStatIt != m_ioRegisters.end())
            gifStatIt->second &= ~kGifFqcMask;
    }

    uint32_t interruptMask = 0u;
    const bool realtime = rtTimerEnabled();
    const uint64_t rtCycles = realtime ? rtTimerCycles(eeCycles) : 0u;''', '''    const bool fast = eeTimerFastOn();
    if (!g_eeTimerFlushing)
    {
        if (fast)
        {
            if (g_gifStatPtr == nullptr && m_ioRegisters.size() != g_gifStatMissSize)
            {
                auto gifStatIt = m_ioRegisters.find(kGifStat);
                if (gifStatIt != m_ioRegisters.end())
                    g_gifStatPtr = &gifStatIt->second;
                else
                    g_gifStatMissSize = m_ioRegisters.size();
            }
            if (g_gifStatPtr != nullptr && (*g_gifStatPtr & kGifFqcMask) != 0u)
                *g_gifStatPtr &= ~kGifFqcMask;
        }
        else
        {
            auto gifStatIt = m_ioRegisters.find(kGifStat);
            if (gifStatIt != m_ioRegisters.end())
                gifStatIt->second &= ~kGifFqcMask;
        }
    }

    uint32_t interruptMask = 0u;
    const bool realtime = rtTimerEnabled();
    const uint64_t rtCycles = realtime ? rtTimerCycles(eeCycles) : 0u;''')

rep('''        const uint64_t timerCycles = (realtime && index == 0u) ? rtCycles : eeCycles;
        const uint64_t clockHz = kEeTimerClockHz[timer.mode & kEeTimerModeClksMask];
        const uint64_t wholeSeconds = timerCycles / kEeClockHz;
        const uint64_t remainingCycles = timerCycles % kEeClockHz;
        const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
        const uint64_t ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
        timer.clockRemainder = scaled % kEeClockHz;''', '''        const uint64_t timerCycles = (realtime && index == 0u) ? rtCycles : eeCycles;
        const uint32_t clks = timer.mode & kEeTimerModeClksMask;
        const uint64_t clockHz = kEeTimerClockHz[clks];
        uint64_t ticks;
        // clockHz = kEeClockHz >> shift; clockRemainder is k * clockHz with k < 2^shift (it only
        // ever becomes 0 or (x * clockHz) % kEeClockHz); anything else takes the old path.
        uint64_t carried = 0u;
        switch (clks)
        {
        case 0u: carried = timer.clockRemainder / kEeTimerClockHz[0]; break;
        case 1u: carried = timer.clockRemainder / kEeTimerClockHz[1]; break;
        case 2u: carried = timer.clockRemainder / kEeTimerClockHz[2]; break;
        default: break;
        }
        if (fast && clks != 3u && carried * clockHz == timer.clockRemainder)
        {
            const uint32_t shift = clks == 0u ? 1u : (clks == 1u ? 5u : 9u);
            const uint64_t total = timerCycles + carried;
            ticks = total >> shift;
            timer.clockRemainder = (total & ((1ull << shift) - 1u)) * clockHz;
        }
        else
        {
            const uint64_t wholeSeconds = timerCycles / kEeClockHz;
            const uint64_t remainingCycles = timerCycles % kEeClockHz;
            const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
            ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
            timer.clockRemainder = scaled % kEeClockHz;
        }''')

s = s.replace('<NL>', chr(92) + 'n')
(here / 'PS2_MEMORY.cpp').write_text(s)
print('wrote', here / 'PS2_MEMORY.cpp')
