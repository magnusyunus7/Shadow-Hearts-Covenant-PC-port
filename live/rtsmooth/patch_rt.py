# Writes PS2_MEMORY.cpp: claude-heapfast's memory code (the live one) where EE Timer 0's real-time
# pacing follows a running average instead of jumping every 100 ms.
#
# Timer 0 drives the game's software clock (the judgement ring hand, battle motion, menu cursor
# repeat). Since 2026-12-03 each emulated cycle counts k times for Timer 0, where k = host time /
# emulated time over the last 100 ms (1..6), so motion keeps real speed when the emulator runs slow.
# Each window's k was applied as measured to the next 100 ms. With PS2X_EE_TIMER_DEBUG, a bench
# battle showed k swinging 1.5 <-> 3.3 from one 100 ms window to the next (field: ~1.0): the game
# clock ran in spurts, and after a one-off hiccup it raced for 100 ms (ring hand past the ring, menu
# cursor shooting down, battle motion lurching).
# Now k moves 1/2^PS2X_EE_TIMER_RT_SMOOTH of the way to each window's measurement (default 2: a
# quarter), a running average with the same long-run level and no spurts. PS2X_EE_TIMER_RT_SMOOTH=0
# = old (each window's k as measured).
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-heapfast' / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')
assert 'claude-rtsmooth' not in src


def sub(old, new):
    global src
    assert src.count(old) == 1, (old[:70], src.count(old))
    src = src.replace(old, new)


sub('''    // Timer-0 cycles for eeCycles emulated cycles.
    uint64_t rtTimerCycles(uint64_t eeCycles)''', '''    // claude-rtsmooth (see patch_rt.py): running-average shift (0 = each window as measured).
    uint32_t rtSmoothShift()
    {
        static const uint32_t shift = []
        {
            const char *v = std::getenv("PS2X_EE_TIMER_RT_SMOOTH");
            uint32_t s = (v && v[0]) ? static_cast<uint32_t>(std::strtoul(v, nullptr, 10)) : 2u;
            s = std::min<uint32_t>(s, 6u);
            if (s == 0u)
                std::fprintf(stderr, "[ee-timer] Timer 0 pacing follows each 100 ms window (PS2X_EE_TIMER_RT_SMOOTH=0)\\n");
            else
                std::fprintf(stderr, "[ee-timer] Timer 0 pacing smoothed: 1/%u of each window's change\\n", 1u << s);
            return s;
        }();
        return shift;
    }

    // Timer-0 cycles for eeCycles emulated cycles.
    uint64_t rtTimerCycles(uint64_t eeCycles)''')

sub('''                    scale = std::clamp<uint64_t>(scale, kRtOne, kRtMaxScale * kRtOne);''',
    '''                    scale = std::clamp<uint64_t>(scale, kRtOne, kRtMaxScale * kRtOne);
                    if (const uint32_t sh = rtSmoothShift(); sh != 0u)
                    {
                        const int64_t cur = static_cast<int64_t>(g_rtScale);
                        const int64_t step = (static_cast<int64_t>(scale) - cur) / (int64_t{1} << sh);
                        scale = static_cast<uint64_t>(std::clamp<int64_t>(cur + step, int64_t{kRtOne}, int64_t{kRtMaxScale * kRtOne}));
                    }''')

(here / 'PS2_MEMORY.cpp').write_text(src, encoding='utf-8')
print('wrote PS2_MEMORY.cpp (Timer 0 pacing running average)')
