// claude-musicfade: a music stop whose "done" message never arrives no longer hangs the game.
//
// The game's sound manager (update 0x386680) stops a piece of music in steps: +0x4e5 = 3 (stopping) and +0x4e6 = 1
// while it waits for the sound driver's reply, whose callback 0x38CF40 raises +0x4e6 to 2; then it releases the
// music itself. When the reply is lost, or arrives for another handle, the wait never ends. The end of a battle waits
// for the sound manager, so the picture stayed white after the final boss (2026-12-18, manager state 11).
// After 90 frames (plus the fade time the game asked for) this raises +0x4e6 to 2, as the callback does.
// PS2X_MUSIC_STOP_TIMEOUT=0 = off, N = frames. PS2X_MUSIC_STOP_LOG=1 = log every reply.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef FADE_TEST
#include "battle_assist.h"
#endif

void sub_00386680_0x386680(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
void sub_0038CF40_0x38cf40(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
extern uint32_t g_ps2xFrameNo;

namespace
{
    constexpr uint32_t kRam = 32u * 1024u * 1024u;
    uint32_t g_wait = 90u;
    bool g_log = false;

    uint32_t rd32(const uint8_t *m, uint32_t a) { uint32_t v; std::memcpy(&v, m + a, 4); return v; }
    bool isSound(uint32_t s) { return s >= 0x100000u && (s & 3u) == 0u && s < kRam - 0x530u; }

#ifdef FADE_TEST
    void weaken(uint8_t *m) // test build only: every enemy has 1 HP, so a fight can be won over and over
    {
        static const bool on = [] { const char *e = std::getenv("PS2X_TEST_WEAK_ENEMY"); return e && e[0] == '1'; }();
        const uint32_t b = on ? shc_battle_assist::activeBattle(m) : 0u;
        for (uint32_t i = 0; b != 0u && i < shc_battle_assist::kActorCount; ++i)
        {
            const uint32_t a = b + i * shc_battle_assist::kActorStride;
            if ((m[a + 0xb0] & 3u) == 3u && (m[a + 0xb4] & 1u) != 0u && static_cast<int32_t>(rd32(m, a + 0x130)) > 1)
            {
                const uint32_t one = 1u;
                std::memcpy(m + a + 0x130, &one, 4);
            }
        }
        static uint32_t last = ~0u;
        const uint32_t s = b ? (m[b + 0x28] | m[b + 0x2a] << 8) : 0u;
        if (on && s != last)
            std::fprintf(stderr, "[fade-test] frame=%u battle=%08x phase %u/%u map %.8s\n", g_ps2xFrameNo, b, s & 255u, s >> 8, reinterpret_cast<const char *>(m + 0x10230c));
        last = s;
    }
#endif

    void soundUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t s = GPR_U32(ctx, 4);
        if (ctx->pc == 0x386680u && isSound(s))
        {
#ifdef FADE_TEST
            weaken(rdram);
#endif
            static uint32_t owner = 0u, request = 0u, since = 0u;
            static bool waiting = false;
            const bool now = rdram[s + 0x4e5u] == 3u && rdram[s + 0x4e6u] == 1u;
            if (!now)
                waiting = false;
            else if (!waiting || owner != s || request != rd32(rdram, s + 0x4e8u))
            {
                waiting = true;
                owner = s;
                request = rd32(rdram, s + 0x4e8u);
                since = g_ps2xFrameNo;
                if (g_log)
                    std::fprintf(stderr, "[music-stop] frame=%u stop %08x sent, music %08x/%08x, fade %u ms\n", g_ps2xFrameNo, request,
                                 rd32(rdram, s + 0x4ecu), rd32(rdram, s + 0x4f0u), rd32(rdram, s + 0x508u));
            }
            else if (g_wait != 0u)
            {
                const uint32_t ms = rd32(rdram, s + 0x508u), fade = ms < 60000u ? ms * 60u / 1000u : 3600u;
                if (g_ps2xFrameNo - since >= g_wait + fade)
                {
                    rdram[s + 0x4e6u] = 2u;
                    waiting = false;
                    std::fprintf(stderr, "[music-stop] frame=%u no reply to stop %08x for %u frames (music %08x/%08x, manager %u/%u): carried on\n", g_ps2xFrameNo,
                                 request, g_ps2xFrameNo - since, rd32(rdram, s + 0x4ecu), rd32(rdram, s + 0x4f0u), rdram[s + 0x51cu], rdram[s + 0x51du]);
                }
            }
        }
        sub_00386680_0x386680(rdram, ctx, runtime);
    }

    void soundReply(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t s = GPR_U32(ctx, 4);
        if (g_log && ctx->pc == 0x38CF40u && isSound(s))
            std::fprintf(stderr, "[music-stop] frame=%u reply for %08x/%08x status %08x; manager waits for %08x/%08x, step %u/%u\n", g_ps2xFrameNo,
                         GPR_U32(ctx, 5), GPR_U32(ctx, 6), GPR_U32(ctx, 7), rd32(rdram, s + 0x4ecu), rd32(rdram, s + 0x4f0u), rdram[s + 0x4e5u], rdram[s + 0x4e6u]);
#ifdef FADE_TEST
        static const bool drop = [] { const char *e = std::getenv("PS2X_TEST_DROP_REPLY"); return e && e[0] == '1'; }();
        if (drop && ctx->pc == 0x38CF40u && isSound(s) && rdram[s + 0x4e5u] == 3u)
        {
            std::fprintf(stderr, "[fade-test] reply dropped\n");
            SET_GPR_S32(ctx, 2, -1);
            ctx->pc = GPR_U32(ctx, 31);
            return;
        }
#endif
        sub_0038CF40_0x38cf40(rdram, ctx, runtime);
    }

    void apply(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("PS2X_MUSIC_STOP_TIMEOUT"); e && e[0] >= '0' && e[0] <= '9')
            g_wait = static_cast<uint32_t>(std::strtoul(e, nullptr, 10));
        if (const char *e = std::getenv("PS2X_MUSIC_STOP_LOG"); e && e[0] == '1')
            g_log = true;
        const bool a = runtime.replaceFunction(0x386680u, &soundUpdate), b = runtime.replaceFunction(0x38CF40u, &soundReply);
        std::fprintf(stderr, "[music-stop] recovery for lost music-stop replies: %s%s\n", a && b ? "on" : "FAILED", g_wait == 0u ? " (off: PS2X_MUSIC_STOP_TIMEOUT=0)" : "");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc music stop", "", 0u, 0u, &apply)
