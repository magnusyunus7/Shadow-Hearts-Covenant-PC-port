# patch_idle2.py: writes idle2_main.cpp, a copy of the generated main loop 0x409CC0
# (C:\shc\port\ps2xRuntime\src\runner\sub_00409CC0_0x409cc0.cpp, game-derived, not in the repo)
# whose second vblank wait gets the same idle skip as the first one.
#
# The frame loop waits twice for the next vblank:
#  - 0x40A21C: calls 0x220400 until the vblank counter reaches the frame interval. Idle skip
#    (PS2X_SHC_IDLE_SKIP, in ps2_runtime_fusion.cpp) already credits 16384 EE cycles per pass.
#  - 0x40A2D0..0x40A2E4: spins until bit 4 of the byte at gp-0x7DC8 (flip pending) is cleared
#    by the vblank handler 0x2202F0. Each pass is 6 instructions and credits 32 EE cycles, and
#    every pass runs the EE timers and the IOP, so reaching the vblank took ~25% of the game
#    thread and emulated time lagged real time.
# The copy passes PS2X_SHC_IDLE_SKIP2 cycles (default 16384, 0 = old 32) to that loop's
# checkpoint. Vblanks are still held to real time by EeScheduler::processDueDeadlines.
# The override replaces every function-table slot of 0x409CC0..0x40A33C.
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path(r'C:\shc\port\ps2xRuntime\src\runner\sub_00409CC0_0x409cc0.cpp').read_text()

old_name = 'sub_00409CC0_0x409cc0'
new_name = 'idle2_sub_00409CC0'
assert src.count('void ' + old_name + '(') == 1
s = src.replace(old_name + '(', new_name + '(')

edge = '''            ctx->pc = 0x40A2D0u;
            if (runtime->eeCheckpointDue()) {'''
assert s.count(edge) == 1, 'wait loop back edge not found'
s = s.replace(edge, '''            ctx->pc = 0x40A2D0u;
            if (runtime->eeCheckpointDue(idle2Cycles())) {''')

first_fn = s.index('// Function: sub_00409CC0')
helper = '''#include <cstdio>
#include <cstdlib>

namespace
{
    // claude-idle2: EE cycles credited per pass of the flip-pending wait at 0x40A2D0.
    uint32_t idle2Cycles()
    {
        static const uint32_t cycles = []
        {
            const char *v = std::getenv("PS2X_SHC_IDLE_SKIP2");
            uint32_t n = 16384u;
            if (v && *v)
            {
                const unsigned long p = std::strtoul(v, nullptr, 0);
                n = p == 0ul ? 32u : static_cast<uint32_t>(p < 32ul ? 32ul : (p > (1ul << 20) ? (1ul << 20) : p));
            }
            std::fprintf(stderr, "[idle-skip2] flip wait at 0x40a2d0 credits %u EE cycles per pass (PS2X_SHC_IDLE_SKIP2, 0 = old 32)<NL>", n);
            return n;
        }();
        return cycles;
    }
}

'''
s = s[:first_fn] + helper + s[first_fn:]

s += '''
// claude-idle2: install the copy in every function-table slot of the original.
#include "game_overrides.h"
void sub_00409CC0_0x409cc0(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
namespace
{
    void idle2Apply(PS2Runtime &)
    {
        const char *v = std::getenv("PS2X_SHC_IDLE_SKIP2");
        if (v && v[0] == '0' && v[1] == 0)
        {
            std::fprintf(stderr, "[idle-skip2] off (PS2X_SHC_IDLE_SKIP2=0)<NL>");
            return;
        }
        unsigned replaced = 0u;
        for (uint32_t addr = 0x409CC0u; addr < 0x40A340u; addr += 4u)
        {
            if (addr < g_ps2RecompiledFunctionTableBase || addr >= g_ps2RecompiledFunctionTableEnd)
                continue;
            const uint32_t slot = (addr - g_ps2RecompiledFunctionTableBase) >> 2;
            if (slot < g_ps2RecompiledFunctionTableSlotCount && g_ps2RecompiledFunctionTable[slot] == &sub_00409CC0_0x409cc0)
            {
                g_ps2RecompiledFunctionTable[slot] = &idle2_sub_00409CC0;
                ++replaced;
            }
        }
        (void)idle2Cycles();
        std::fprintf(stderr, "[idle-skip2] main loop 0x409cc0 replaced in %u table slots<NL>", replaced);
    }
}
PS2_REGISTER_GAME_OVERRIDE("shc flip-wait idle skip", "", 0u, 0u, &idle2Apply)
'''
s = s.replace('<NL>', chr(92) + 'n')  # (a literal backslash-n is mangled by shell edits)
(here / 'idle2_main.cpp').write_text(s)
print('wrote', here / 'idle2_main.cpp')
