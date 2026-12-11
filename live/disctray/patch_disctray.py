# patch_disctray.py: CD.cpp here = claude-discswap's CD.cpp plus the disc tray.
# At its "Place DISC 2 in the disc tray" screen the game (0x22aa10) waits in disc state 3 until
# sceCdStatus returns 1 (tray open); only then does it look at the disc. The port never said so, so
# the disc change of Ctrl+F7 was made but the game stayed on that screen.
from pathlib import Path
here = Path(__file__).resolve().parent
s = (here.parent / 'claude-discswap' / 'CD.cpp').read_text(encoding='utf-8')


def sub(a, b):
    global s
    assert s.count(a) == 1, a
    s = s.replace(a, b)


sub('''        void applyPendingDiscSwap(uint8_t *rdram)
        {
''', '''        // claude-disctray: a disc was changed while the game waited for one; the next sceCdStatus
        // tells it the tray is open (game thread only).
        bool g_discTrayOpened = false;

        uint32_t discState(const uint8_t *rdram)
        {
            uint32_t state = 0;
            if (rdram)
                std::memcpy(&state, rdram + kDiscStateAddr, sizeof(state));
            return state;
        }

        void applyPendingDiscSwap(uint8_t *rdram)
        {
''')
sub('''            current = want;
            discSwapSetCurrent(want);
''', '''            current = want;
            discSwapSetCurrent(want);
            g_discTrayOpened = true;
''')
sub('''        applyPendingDiscSwap(rdram);
        setReturnS32(ctx, g_cdInitialized ? 6 : 0);
''', '''        applyPendingDiscSwap(rdram);
        if (g_discTrayOpened && discState(rdram) == 3u)
        {
            g_discTrayOpened = false;
            std::fprintf(stderr, "[disc] told the game that the disc tray was opened\\n");
            setReturnS32(ctx, 1); // SCECdStatShellOpen
            return;
        }
        setReturnS32(ctx, g_cdInitialized ? 6 : 0);
''')
(here / 'CD.cpp').write_text(s, encoding='utf-8')
