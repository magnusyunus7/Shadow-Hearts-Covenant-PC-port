# Writes GS_FRONTEND.cpp: claude-gsfast's asynchronous GS frontend (runs posted to row strips that
# any helper draws, the GS thread keeps going) adapted to the current rasteriser (claude-gstitle
# GS_CPU_BACKEND.cpp), whose row bands are 1 << PS2X_GS_BAND_SHIFT rows (default 4) instead of 16.
# Strip s now holds the bands with (y >> shift) % 32 == s, so a strip mask matches the rows the
# backend gives that strip. PS2X_GS_ASYNC=0 is the old synchronous path.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gsfast' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old, src.count(old))
    src = src.replace(old, new)


# Same setting and default as the backend's bandShiftSetting().
sub('''        // Row strips: strip s holds the 16-row bands with (y / 16) % kStrips == s.''',
    '''        // claude-gsasync2: band height as in the CPU backend (PS2X_GS_BAND_SHIFT, default 2,
        // or 4 with PS2X_GS_FASTRAST=0), so strip s is exactly the rows DrawRowsUnlocked(s, kStrips)
        // draws.
        static int asyncBandShift()
        {
            static const int shift = [] {
                const char *f = std::getenv("PS2X_GS_FASTRAST");
                const int def = (f && f[0] == '0') ? 4 : 2;
                const char *v = std::getenv("PS2X_GS_BAND_SHIFT");
                const int s = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : def;
                return s < 0 ? 0 : s > 8 ? 8 : s;
            }();
            return shift;
        }

        // Row strips: strip s holds the bands with (y >> asyncBandShift()) % kStrips == s.''')
sub('''            const long long s0 = minY >> 4, s1 = maxY >> 4;''',
    '''            const int shift = asyncBandShift();
            const long long s0 = minY >> shift, s1 = maxY >> shift;''')
sub('''// async: row strips the draw can touch (bit s: rows with (y / 16) % 32 == s)''',
    '''// async: row strips the draw can touch (bit s: rows with (y >> band shift) % 32 == s)''')

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote GS_FRONTEND.cpp')
