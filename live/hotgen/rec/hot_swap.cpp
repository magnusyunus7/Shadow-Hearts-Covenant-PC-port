// hot_swap.cpp: puts the functions written by hotgen.py in place of the recompiler's, in the game's function tables.
// An entry is only changed while it still points to the function it was written from, so other replacements stay.
// PS2X_HOTGEN=0 leaves the recompiler's functions in place.
#include "hot.h"
#include "game_overrides.h"
#include <cstdio>
#include <cstdlib>
// TEST BUILD (rec): every PS2X_HOTREC_EVERY seconds (15) it writes the RAM to <PS2X_HOTREC>-<n>.ram and, for the rest of that frame and
// the two after it, the registers at the start of calls of these functions (up to 48 per function) to <PS2X_HOTREC>-<n>.reg.
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
extern uint32_t g_ps2xFrameNo;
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
namespace
{
    std::unordered_map<uint32_t, const HotFunction *> g_at; // by entry address; null: in two banks, not recorded
    std::string g_prefix;
    void record(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        using C = std::chrono::steady_clock;
        static const double every = [] { const char *e = std::getenv("PS2X_HOTREC_EVERY"); return e ? std::atof(e) : 15.0; }();
        static C::time_point last = C::now();
        static bool active = false;
        static uint32_t from = 0, number = 0;
        static std::vector<uint8_t> regs;
        static std::unordered_map<const HotFunction *, uint32_t> count;
        const HotFunction *h = g_at.at(ctx->pc);
        if (active && g_ps2xFrameNo - from > 2u)
        {
            active = false;
            const std::string name = g_prefix + "-" + std::to_string(number++) + ".reg";
            if (FILE *f = std::fopen(name.c_str(), "wb")) { std::fwrite(regs.data(), 1, regs.size(), f); std::fclose(f); }
            std::fprintf(stderr, "[hotrec] %s: %zu calls of %zu functions\n", name.c_str(), regs.size() / sizeof(R5900Context), count.size());
            last = C::now();
        }
        else if (!active && number < 14u && g_ps2xFrameNo != from && std::chrono::duration<double>(C::now() - last).count() >= every)
        {
            active = true; from = g_ps2xFrameNo; regs.clear(); count.clear();
            auto *copy = new std::vector<uint8_t>(rdram, rdram + (32u << 20));
            const std::string name = g_prefix + "-" + std::to_string(number) + ".ram";
            std::thread([copy, name] { if (FILE *f = std::fopen(name.c_str(), "wb")) { std::fwrite(copy->data(), 1, copy->size(), f); std::fclose(f); } delete copy; }).detach();
        }
        if (active && ++count[h] <= 48u)
        {
            const uint8_t *p = reinterpret_cast<const uint8_t *>(ctx);
            regs.insert(regs.end(), p, p + sizeof(R5900Context));
        }
        h->hot(rdram, ctx, runtime);
    }
}
void hotgenSet(bool on, bool say) // on the game thread
{
    uint32_t functions = 0, all = 0, changed = 0, entries = 0;
    for (const HotUnit *u : kUnits)
        for (uint32_t i = 0; i < u->count && !g_prefix.empty(); ++i)
            for (uint32_t k = 0; k < u->list[i].entryCount; ++k)
                g_at[u->list[i].entries[k]] = &u->list[i];
    for (const HotUnit *u : kUnits)
        for (uint32_t i = 0; i < u->count; ++i, ++all)
        {
            const HotFunction &h = u->list[i];
            uint32_t n = 0;
            for (uint32_t k = 0; k < h.entryCount; ++k, ++entries)
                {
                const bool ok = exchange(h, h.entries[k], h.before, g_prefix.empty() ? h.hot : &record);
                n += ok;
            }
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
        if (const char *p = std::getenv("PS2X_HOTREC"))
            g_prefix = p;
        const char *e = std::getenv("PS2X_HOTGEN");
        if (!e || e[0] != '0')
            hotgenSet(true, true);
    }
}
PS2_REGISTER_GAME_OVERRIDE("shc hot functions", "", 0u, 0u, &apply)
