# patch_musicfix.py: claude-ioptrim's IOP sources, with the timer counter restarting at the compare
# match (as the hardware does with "zero return") before the compare handler runs.
# The sound driver (SDRV_IOP.IRX) programs a 1 ms timer: its handler reads the counter and returns the
# 1 ms compare again (or counter + 1536 when it ran late). The port restarted the counter only after the
# handler, so the handler saw a full period on it, took the late path and stretched or wrapped the next
# period. PS2X_IOP_TIMER_ZR=0 = as before.
from pathlib import Path
import shutil
here = Path(__file__).resolve().parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(here.parent / 'claude-ioptrim' / 'src', src)
p = src / 'emulator' / 'imports' / 'iop_timrman.cpp'
t = p.read_text(encoding='utf-8')

old = '''        const bool kKeepUnfinished = '''
assert t.count(old) == 1
t = t.replace(old, '''        // claude-musicfix: counter back to 0 at the compare match, before the handler runs.
        const bool kZeroReturn = []
        {
            const char *v = std::getenv("PS2X_IOP_TIMER_ZR");
            const bool on = !(v && v[0] == '0');
            std::fprintf(stderr, "[iop-timer] counter restarts at the compare match before the handler: %s (PS2X_IOP_TIMER_ZR)\\n", on ? "on" : "off");
            return on;
        }();
        const bool kKeepUnfinished = ''', 1)

old = '''            const Callback callback = compareDue ? timer.compareCallback : timer.overflowCallback;
            timer.compareCycle = UINT64_MAX;
            timer.overflowCycle = UINT64_MAX;
'''
assert t.count(old) == 1
t = t.replace(old, '''            const Callback callback = compareDue ? timer.compareCallback : timer.overflowCallback;
            const uint64_t matchCycle = compareDue ? timer.compareCycle : currentCycle; // claude-musicfix
            const bool zeroReturn = kZeroReturn && compareDue;
            if (zeroReturn)
            {
                timer.counterBase = 0u;
                timer.counterBaseCycle = matchCycle; // the handler reads the time since the match
            }
            timer.compareCycle = UINT64_MAX;
            timer.overflowCycle = UINT64_MAX;
''', 1)

old = '''            if (compareDue)
                timer.compare = timer.width == 16u ? (result & 0xFFFFu) : result;
            timer.counterBase = 0u;
            timer.counterBaseCycle = currentCycle;
            schedule(timer, currentCycle);
'''
assert t.count(old) == 1
t = t.replace(old, '''            if (compareDue)
                timer.compare = timer.width == 16u ? (result & 0xFFFFu) : result;
            if (zeroReturn)
            {
                // claude-musicfix: the counter kept running from the match; the next match is the new
                // compare counted from there.
                if (timer.counterBaseCycle != matchCycle)
                {
                    timer.counterBase = 0u;
                    timer.counterBaseCycle = matchCycle;
                }
                schedule(timer, currentCycle);
                // A handler that ran late can return a compare the counter has already passed. On the PS2 it
                // runs at once and never does; here the counter would go all the way round first (about
                // 2 minutes for the 32-bit note timer, a stuck note). Such a compare matches now.
                const uint32_t lateCompare = timer.width == 16u ? (timer.compare & 0xFFFFu) : timer.compare;
                if (timer.compareCallback.function != 0u && lateCompare <= counterValue(timer, currentCycle))
                {
                    static uint64_t lateMatches = 0u;
                    if (++lateMatches <= 20u || lateMatches % 1000u == 0u)
                        std::fprintf(stderr, "[iop-timer] late compare #%llu: timer %zu compare 0x%x already passed (counter 0x%x), matches now\\n",
                                     static_cast<unsigned long long>(lateMatches), index, lateCompare, counterValue(timer, currentCycle));
                    timer.compareCycle = currentCycle + ticksToCycles(timer, 1u);
                }
                continue;
            }
            timer.counterBase = 0u;
            timer.counterBaseCycle = currentCycle;
            schedule(timer, currentCycle);
''', 1)
p.write_text(t, encoding='utf-8')
print('patched', p)
