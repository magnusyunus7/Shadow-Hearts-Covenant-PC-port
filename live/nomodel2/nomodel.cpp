// claude-nomodel2: looking for a part of a model that is not there must not freeze the game.
//
// 0x2406B0 looks for a part of a model by name: it compares the part's own name and calls itself for the part's first
// child and next sibling (numbers at +0xD/+0xF of its data; 0xFF = none). An event script can ask for a part of a
// character whose model is not loaded, for example while an area is being left; the model is then address 0. Low memory
// reads as zeros here, so "part 0" has part 0 as its child and the search never ends: its stack runs down through all of
// the game's memory and the picture stops for good. Seen once, in SO_00_U on disc 2, during a jump made by the area tour.
// An empty model now has no parts: the answer is 0, the game's own "not found".
// 0x240840 puts an animation on every part of a model in the same way (its callers do not all test for a model): an empty
// model has no parts to put it on. 0x240790, the third function of this kind, is only called with a model. The other
// short functions that call themselves were read too: they stop at the end of their lists. The longer ones were not read.
// PS2X_MODEL_GUARD=0 = the game's own code. PS2X_MODEL_GUARD_TEST=<n>: a test; every n-th search gets an empty model
// (the function's calls to itself are not counted). PS2X_MODEL_GUARD_TEST2=<n>: the same for the second function.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>

void sub_002406B0_0x2406b0(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
void sub_00240840_0x240840(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

namespace
{
    constexpr uint32_t kFind = 0x2406B0u, kAnimate = 0x240840u, kOwn1 = 0x240718u, kOwn2 = 0x240758u, kOwn3 = 0x24092Cu, kOwn4 = 0x240964u, kFirstGameAddress = 0x100000u;
    bool g_guard = true;
    uint32_t g_test = 0u, g_test2 = 0u, g_searches = 0u, g_animations = 0u;
    uint64_t g_empty = 0u;

    void findPart(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (ctx->pc == kFind)
        {
            const uint32_t back = GPR_U32(ctx, 31);
            if (g_test != 0u && back != kOwn1 && back != kOwn2 && ++g_searches % g_test == 0u)
            {
                std::fprintf(stderr, "[model-guard] test: search %u, asked for at %08x, gets an empty model\n", g_searches, back - 8u);
                SET_GPR_U64(ctx, 4, 0u);
            }
            if (g_guard && GPR_U32(ctx, 4) < kFirstGameAddress)
            {
                if ((++g_empty & (g_empty - 1u)) == 0u)
                    std::fprintf(stderr, "[model-guard] search in an empty model (%08x), asked for at %08x: not found (%llu so far)\n",
                                 GPR_U32(ctx, 4), GPR_U32(ctx, 31) - 8u, static_cast<unsigned long long>(g_empty));
                SET_GPR_U64(ctx, 2, 0u);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
        }
        sub_002406B0_0x2406b0(rdram, ctx, runtime);
    }

    void animateParts(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (g_test2 != 0u && ctx->pc == kAnimate && GPR_U32(ctx, 31) != kOwn3 && GPR_U32(ctx, 31) != kOwn4 && ++g_animations % g_test2 == 0u)
        {
            std::fprintf(stderr, "[model-guard] test: animation %u, asked for at %08x, gets an empty model\n", g_animations, GPR_U32(ctx, 31) - 8u);
            SET_GPR_U64(ctx, 4, 0u);
        }
        if (g_guard && ctx->pc == kAnimate && GPR_U32(ctx, 4) < kFirstGameAddress)
        {
            static uint64_t n = 0u;
            if ((++n & (n - 1u)) == 0u)
                std::fprintf(stderr, "[model-guard] animation for an empty model (%08x), asked for at %08x: left out (%llu so far)\n",
                             GPR_U32(ctx, 4), GPR_U32(ctx, 31) - 8u, static_cast<unsigned long long>(n));
            ctx->pc = GPR_U32(ctx, 31);
            return;
        }
        sub_00240840_0x240840(rdram, ctx, runtime);
    }

    void apply(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("PS2X_MODEL_GUARD"); e && e[0] == '0')
            g_guard = false;
        if (const char *e = std::getenv("PS2X_MODEL_GUARD_TEST"))
            g_test = static_cast<uint32_t>(std::strtoul(e, nullptr, 10));
        if (const char *e = std::getenv("PS2X_MODEL_GUARD_TEST2"))
            g_test2 = static_cast<uint32_t>(std::strtoul(e, nullptr, 10));
        const bool ok = runtime.replaceFunction(kFind, &findPart) && runtime.replaceFunction(kAnimate, &animateParts);
        std::fprintf(stderr, "[model-guard] searches in empty models: %s%s\n", ok ? "stopped" : "FAILED", g_guard ? "" : " (off: PS2X_MODEL_GUARD=0)");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc empty models", "", 0u, 0u, &apply)
