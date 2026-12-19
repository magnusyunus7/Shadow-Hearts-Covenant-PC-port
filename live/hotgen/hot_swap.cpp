// hot_swap.cpp: puts the functions written by hotgen.py in place of the recompiler's, in the game's function tables.
// An entry is only changed while it still points to the function it was written from, so other replacements stay.
// PS2X_HOTGEN=0 leaves the recompiler's functions in place.
#include "hot.h"
#include "game_overrides.h"
#include <cstdio>
#include <cstdlib>
extern const HotUnit g_hotUnit0, g_hotUnit1, g_hotUnit2, g_hotUnit3, g_hotUnit4, g_hotUnit5, g_hotUnit6, g_hotUnit7;
namespace ps2x_overlay { bool exchange(const char *bank, uint32_t address, PS2Runtime::RecompiledFunction before, PS2Runtime::RecompiledFunction after); }
namespace
{
    const HotUnit *const kUnits[] = {&g_hotUnit0, &g_hotUnit1, &g_hotUnit2, &g_hotUnit3, &g_hotUnit4, &g_hotUnit5, &g_hotUnit6, &g_hotUnit7};
    bool exchange(const HotFunction &h, uint32_t address, PS2Runtime::RecompiledFunction before, PS2Runtime::RecompiledFunction after)
    {
        if (h.bank[0])
            return ps2x_overlay::exchange(h.bank, address, before, after);
        if (address < g_ps2RecompiledFunctionTableBase || address >= g_ps2RecompiledFunctionTableEnd || (address & 3u) != 0u)
            return false;
        PS2Runtime::RecompiledFunction &slot = g_ps2RecompiledFunctionTable[(address - g_ps2RecompiledFunctionTableBase) >> 2];
        if (slot != before)
            return false;
        slot = after;
        return true;
    }
}
void hotgenSet(bool on, bool say) // on the game thread
{
    uint32_t functions = 0, all = 0, changed = 0, entries = 0;
    for (const HotUnit *u : kUnits)
        for (uint32_t i = 0; i < u->count; ++i, ++all)
        {
            const HotFunction &h = u->list[i];
            uint32_t n = 0;
            for (uint32_t k = 0; k < h.entryCount; ++k, ++entries)
                n += on ? exchange(h, h.entries[k], h.before, h.hot) : exchange(h, h.entries[k], h.hot, h.before);
            functions += n != 0u;
            changed += n;
            if (say && n != h.entryCount)
                std::fprintf(stderr, "[hotgen] %s: %u of %u entries\n", h.name, n, h.entryCount);
        }
    if (say)
        std::fprintf(stderr, "[hotgen] %u of %u functions, %u of %u entries\n", functions, all, changed, entries);
}
namespace
{
    void apply(PS2Runtime &)
    {
        const char *e = std::getenv("PS2X_HOTGEN");
        if (!e || e[0] != '0')
            hotgenSet(true, true);
    }
}
PS2_REGISTER_GAME_OVERRIDE("shc hot functions", "", 0u, 0u, &apply)
