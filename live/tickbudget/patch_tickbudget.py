# patch_tickbudget.py: run once on a copy of claude-sndtimer\src (src\emulator\imports\iop_timrman.cpp).
# The sound driver's sequencer tick (SDRV_IOP timer 5 handler 0x8DF48: busy flag, sequencer 0x81CDC,
# next interval) sometimes needs more than the 100,000 instructions an IOP timer callback got.
# The call is then thrown away and restarted from the top at the next fire, so it never finishes
# (in game: ~350 restarts/s, the game thread starved, frozen), and with the old handling the
# leftover v0 became a garbage/zero interval (stuck or silent music).
# Default budget is now 20,000,000 (PS2X_IOP_TIMER_BUDGET still overrides it), and every
# callback that needed more than 100,000 instructions is logged ("[iop-timer] long handler").
from pathlib import Path

f = Path(__file__).resolve().parent / 'src' / 'emulator' / 'imports' / 'iop_timrman.cpp'
s = f.read_text()


def rep(old, new):
    global s
    assert s.count(old) == 1, old[:70]
    s = s.replace(old, new)


rep('return n ? static_cast<uint32_t>(n) : 100000u;', 'return n ? static_cast<uint32_t>(n) : 20000000u; // claude-tickbudget (was 100000)')
rep('''            const bool returned = callback.function == 0u || g_lastCallReturned;
''', '''            const bool returned = callback.function == 0u || g_lastCallReturned;
            if (returned && callback.function != 0u && g_lastCallInstructions > 100000u)
            {
                static uint64_t longCalls = 0u;
                if (++longCalls <= 200u || longCalls % 100u == 0u)
                    std::fprintf(stderr, "[iop-timer] long handler #%llu: timer %zu handler 0x%x finished after %u instructions<NL>",
                                 static_cast<unsigned long long>(longCalls), index, callback.function, g_lastCallInstructions);
            }
''')
s = s.replace('<NL>', chr(92) + 'n')
f.write_text(s)
print('patched', f)
