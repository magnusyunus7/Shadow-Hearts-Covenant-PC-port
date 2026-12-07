# Writes PS2_MEMORY.cpp: claude-dmapool's memory code (the live one) where the three EE timer option
# switches are read from plain globals.
#
# Play profile (gsbattle, battles): advanceEeTimers runs at every recompiled checkpoint, and each
# call asked eeTimerBatchOn() and rtTimerEnabled(); those are function-local statics (thread-safe
# init guard, not inlined), 1.1% of the game thread on their own. Each switch is now read once, on
# first use exactly as before, into a global byte that later calls test directly. Same values.
# PS2X_EE_TIMER_FLAG_CACHE=0 = ask the old functions every time.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-dmapool' / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')
assert 'claude-heapfast' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('    bool rtTimerEnabled()\n    {\n', '    bool rtTimerEnabledRead()\n    {\n')
sub('    bool eeTimerBatchOn()\n    {\n', '    bool eeTimerBatchOnRead()\n    {\n')
sub('    bool eeTimerFastOn()\n    {\n', '    bool eeTimerFastOnRead()\n    {\n')

wrappers = '''
    // claude-heapfast: each switch read once (on first use, as before), then from a plain global.
    // -1 = not read yet, 0/1 = value, -2 = PS2X_EE_TIMER_FLAG_CACHE=0 (ask the function every time).
    int8_t g_rtTimerCache = -1, g_eeTimerBatchCache = -1, g_eeTimerFastCache = -1;
    inline bool cachedFlag(int8_t &cache, bool (*read)())
    {
        const int8_t c = cache;
        if (c >= 0)
            return c != 0;
        if (c == -1)
        {
            const char *v = std::getenv("PS2X_EE_TIMER_FLAG_CACHE");
            if (v && v[0] == '0')
            {
                cache = -2;
                return read();
            }
            const bool value = read();
            cache = value ? 1 : 0;
            return value;
        }
        return read();
    }
    inline bool rtTimerEnabled() { return cachedFlag(g_rtTimerCache, rtTimerEnabledRead); }
    inline bool eeTimerBatchOn() { return cachedFlag(g_eeTimerBatchCache, eeTimerBatchOnRead); }
    inline bool eeTimerFastOn() { return cachedFlag(g_eeTimerFastCache, eeTimerFastOnRead); }
}

// Applies the accumulated cycles and works out the next flush point.'''
sub('''
}

// Applies the accumulated cycles and works out the next flush point.''', wrappers)

# Every call must come after the wrappers (the definitions above were renamed).
for name in ('rtTimerEnabled()', 'eeTimerBatchOn()', 'eeTimerFastOn()'):
    head = src[:src.find('claude-heapfast: each switch')]
    assert head.count(name) == 0, name  # no call before the wrappers (definitions were renamed)

(here / 'PS2_MEMORY.cpp').write_text(src, encoding='utf-8')
print('wrote PS2_MEMORY.cpp (EE timer switches from globals)')
