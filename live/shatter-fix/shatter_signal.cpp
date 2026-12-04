// claude-shatterfix: keeps the battle's "ready" signal for the battle-entry glass-shatter
// effect until the effect can see it.
//
// The effect (singleton at gp-0x7C04 = 0x43FDEC, per-frame method 0x3E6710) runs a state
// machine at obj+0x1F4 (0 -> 10 -> 1 -> 2 -> 3 -> 4 -> 9999 -> destroyed, frame counter at
// +0x1F8). In state 2 (cracked screen shown) it waits for the sub-state at obj+0x1FC to be 1.
// BATTLE.BIN sets that sub-state once, through 0x3E7260, as soon as the battle has finished
// loading; the sub-state falls back to 2 after 9 frames (counter at +0x200).
// On a PS2 the battle loads from disc, so the effect is already waiting in state 2. In the port
// the load is nearly instant: the signal arrives during states 0/10/1 (the first ~19 frames),
// expires, and the effect stays in state 2 for good. It then keeps re-uploading its 16-bit
// screenshot into GS block 0x2A00 every frame, through the battle and the scenes after it,
// which is the same VRAM the pause screen uses for its 24-bit screen grab: pausing a cutscene
// after such a battle shows one frame of garbage (green/purple confetti) when skipping.
// Fix: while the effect is still in state 0, 10 or 1 and the signal is set, reset the
// signal's 9-frame timer, so the signal is still there when the effect reaches state 2.
// With PS2 timing the signal never arrives that early, so nothing changes there.
// PS2X_SHC_SHATTER_SIGNAL=0 turns it off.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

void sub_003E6710_0x3e6710(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

namespace
{
    constexpr uint32_t kEffectUpdate = 0x3E6710u;
    constexpr uint32_t kStateOff = 0x1F4u;
    constexpr uint32_t kSubStateOff = 0x1FCu;
    constexpr uint32_t kSubCounterOff = 0x200u;
    unsigned g_held = 0u;

    uint32_t load32(const uint8_t *rdram, uint32_t addr)
    {
        uint32_t v;
        std::memcpy(&v, rdram + (addr & 0x1FFFFFFu), 4);
        return v;
    }

    void store32(uint8_t *rdram, uint32_t addr, uint32_t v)
    {
        std::memcpy(rdram + (addr & 0x1FFFFFFu), &v, 4);
    }

    void effectUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (ctx->pc == kEffectUpdate)
        {
            const uint32_t obj = GPR_U32(ctx, 4);
            if (obj >= 0x100000u && obj < 0x2000000u - 0x210u)
            {
                const uint32_t state = load32(rdram, obj + kStateOff);
                if ((state == 0u || state == 10u || state == 1u) && load32(rdram, obj + kSubStateOff) == 1u)
                {
                    store32(rdram, obj + kSubCounterOff, 0u);
                    if (g_held++ == 0u || std::getenv("PS2X_SHC_SHATTER_TRACE"))
                        std::fprintf(stderr, "[shatter:signal] battle-ready signal held (effect 0x%x in state %u)\n", obj, state);
                }
            }
        }
        sub_003E6710_0x3e6710(rdram, ctx, runtime);
    }

    // 0x3EA9B0 is the vtable thunk the game calls the update through (j 0x3E6710 with
    // a0 -= 0x20 in the delay slot); the generated thunk calls the update directly, not
    // through the function table, so it is replaced as well.
    void effectUpdateThunk(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        SET_GPR_S32(ctx, 4, (int32_t)(GPR_U32(ctx, 4) - 0x20u));
        ctx->pc = kEffectUpdate;
        effectUpdate(rdram, ctx, runtime);
    }

    void apply(PS2Runtime &runtime)
    {
        const char *v = std::getenv("PS2X_SHC_SHATTER_SIGNAL");
        if (v && v[0] == '0')
        {
            std::fprintf(stderr, "[shatter:signal] off (PS2X_SHC_SHATTER_SIGNAL=0)\n");
            return;
        }
        const bool ok = runtime.replaceFunction(kEffectUpdate, &effectUpdate) &&
                        runtime.replaceFunction(0x3EA9B0u, &effectUpdateThunk);
        std::fprintf(stderr, "[shatter:signal] battle-ready signal fix %s\n", ok ? "on" : "FAILED to install");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc shatter battle-ready signal", "", 0u, 0u, &apply)
