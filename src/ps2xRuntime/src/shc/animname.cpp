// claude-animname: setting animated values by name, done natively.
//
// 0x25ED60 sets one animated value of a model part: it compares the value's name with up to 11 texts ("Scale",
// "TexAlpha", "AddColor", "PolCol", "Life", "rotateZ", "scaleX", ... "transZ"), each by a guest call of the
// string compare 0x261540. Lightning moves with many small effect models do this thousands of times a frame.
//  - 0x261540 (strncmp: 0 = same, 1 = different): natively.
//  - 0x25ED60, for parts of kind 6: rotateZ/scaleX/scaleY/transX/transY/transZ (one calculation, one float stored)
//    and PolColR/G/B/A (one calculation, one byte; A also sets the part's visible bit) natively.
//    Everything else runs the game's own code.
// PS2X_ANIM_NATIVE=0 = the game's own code; 2 = both, compared. PS2X_ANIM_STATS=1 = counts.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

void sub_00261540_0x261540(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
void sub_0025ED60_0x25ed60(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

namespace
{
    constexpr uint32_t kRam = 32u * 1024u * 1024u;
    int g_mode = 1;
    bool g_stats = false;
    struct Store { uint32_t at = 0, bits = 0, size = 4, at2 = 0; uint8_t byte2 = 0; }; // one value, and one more byte if at2
    enum { kDone, kTable0, kTable1, kTable2, kTable3, kTable4, kNoInit, kIndex, kNoPart, kType, kOther, kKinds };
    uint64_t g_count[kKinds], g_cmp, g_cmpOwn, g_checked, g_bad;

    uint32_t rd32(const uint8_t *m, uint32_t a) { uint32_t v; std::memcpy(&v, m + a, 4); return v; }
    bool ram(uint32_t a, uint32_t n) { return a != 0u && a < kRam && kRam - a >= n; }

    // The game's compare: first characters, then up to n, both ends stop it. With n = 0 only the first characters count.
    // False: an address outside plain RAM, run the game's code.
    bool compare(const uint8_t *m, uint32_t a, uint32_t b, uint32_t n, uint32_t &differs)
    {
        if (n > 4096u || !ram(a, n + 8u) || !ram(b, n + 8u))
            return false;
        differs = 1u;
        if (m[a] != m[b])
            return true;
        for (uint32_t i = 0; i < n; ++i)
        {
            if (m[a + i] != m[b + i])
                return true;
            if (m[a + i] == 0u)
                break;
        }
        differs = 0u;
        return true;
    }

    void note(const char *what, uint32_t a, uint32_t b, uint32_t mine, uint32_t game)
    {
        if (++g_bad <= 20u)
            std::fprintf(stderr, "[anim-native] DIFFERENT %s %08x %08x: native %08x, game %08x\n", what, a, b, mine, game);
    }
    void checked()
    {
        if ((++g_checked & (g_checked - 1u)) == 0u || (g_checked & 0xFFFFFu) == 0u)
            std::fprintf(stderr, "[anim-native] check: %llu compared, %llu differ\n", (unsigned long long)g_checked, (unsigned long long)g_bad);
    }

    void stringCompare(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t a = GPR_U32(ctx, 4), b = GPR_U32(ctx, 5), n = GPR_U32(ctx, 6), ra = GPR_U32(ctx, 31);
        uint32_t d = 0u;
        if (g_mode == 0 || ctx->pc != 0x261540u || !compare(rdram, a, b, n, d))
        {
            ++g_cmpOwn;
            sub_00261540_0x261540(rdram, ctx, runtime);
            return;
        }
        ++g_cmp;
        if (g_mode == 2)
        {
            sub_00261540_0x261540(rdram, ctx, runtime);
            if (ctx->pc == ra)
            {
                checked();
                if (GPR_U64(ctx, 2) != d)
                    note("compare", a, b, d, GPR_U32(ctx, 2));
            }
            return;
        }
        SET_GPR_U64(ctx, 2, d);
        ctx->pc = ra;
    }

    // What 0x25ED60 would do: kDone with what it stores, else why it is left to the game.
    int plan(const uint8_t *m, const R5900Context *ctx, Store &st)
    {
        const uint32_t obj = GPR_U32(ctx, 4), name = GPR_U32(ctx, 6), flag = GPR_U32(ctx, 28) - 0x7D0Cu;
        const uint64_t idx = GPR_U64(ctx, 8);
        if (!ram(flag, 1u) || m[flag] == 0u)
            return kNoInit;
        if (idx > 0x7FFFu || !ram(obj, 0x540u) || !ram(name, 64u))
            return kIndex;
        bool colour = false;
        for (uint32_t i = 0; i < 5u && !colour; ++i)
        {
            uint32_t d = 0u;
            if (!compare(m, name, rd32(m, 0x42D7F0u + i * 4u), rd32(m, 0x4335A0u + i * 4u), d))
                return kOther;
            if (d == 0u && i == 3u)
                colour = true;
            else if (d == 0u)
                return kTable0 + static_cast<int>(i);
        }
        const uint32_t counts = rd32(m, obj + 0x5Cu), parts = rd32(m, obj + 0x48u);
        if (!ram(counts, 8u) || (m[counts + 4u] | m[counts + 5u] << 8) <= static_cast<int>(idx) || !ram(parts + static_cast<uint32_t>(idx) * 4u, 4u))
            return kNoPart;
        const uint32_t part = rd32(m, parts + static_cast<uint32_t>(idx) * 4u);
        if (!ram(part, 0x400u) || (part & 3u) != 0u)
            return kNoPart;
        const uint32_t head = rd32(m, part);
        if (!ram(head, 0x18u))
            return kNoPart;
        if (((m[head + 0x15u] & 15u) >> 1) != 6u)
            return kType;
        const auto f32 = [](uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; };
        const float v = FPU_CVT_S_W(static_cast<int32_t>(GPR_U32(ctx, 7)));
        if (colour)
        {
            const uint32_t last = rd32(m, 0x4335ACu);
            if (last >= 60u)
                return kTable3;
            const uint8_t c = m[name + last];
            const uint32_t k = c == 'R' ? 0u : c == 'G' ? 1u : c == 'B' ? 2u : c == 'A' ? 3u : 4u;
            if (k == 4u)
                return kTable3;
            const float two31 = f32(0x4F000000u), f = FPU_MUL_S(v, f32(rd32(m, obj + 0x520u + k * 4u)));
            const uint32_t n = FPU_C_OLE_S(two31, f) ? static_cast<uint32_t>(FPU_CVT_W_S(FPU_SUB_S(f, two31))) | 0x80000000u
                                                     : static_cast<uint32_t>(FPU_CVT_W_S(f));
            st.size = 1u;
            st.bits = n & 255u;
            st.at = part + (k == 3u ? 0x2B3u : 0x3D0u + k);
            if (k == 3u)
            {
                st.at2 = part + 0x2B2u;
                st.byte2 = static_cast<uint8_t>(st.bits != 0u ? m[st.at2] | 1u : m[st.at2] & 0xFEu);
            }
            return kDone;
        }
        static constexpr uint32_t kText[6] = {0x4335B8u, 0x4335C0u, 0x4335C8u, 0x4335D0u, 0x4335D8u, 0x4335E0u};
        static constexpr uint32_t kLen[6] = {7u, 6u, 6u, 6u, 6u, 6u};
        int which = 0;
        for (; which < 6; ++which)
        {
            uint32_t d = 1u;
            if (!compare(m, name, kText[which], kLen[which], d))
                return kOther;
            if (d == 0u)
                break;
        }
        if (which == 6)
            return kOther;
        uint32_t &at = st.at;
        float out = 0.0f;
        switch (which)
        {
        case 0:
            at = part + 0x3B8u;
            out = FPU_DIV_S(v, f32(0xC5800000u));
            if (!FPU_C_OLE_S(out, f32(0x40490FD8u)))
                out = FPU_SUB_S(out, f32(0x40C90FD8u));
            if (FPU_C_OLT_S(out, f32(0xC0490FD8u)))
                out = FPU_ADD_S(out, f32(0x40C90FD8u));
            break;
        case 1: at = part + 0x3B0u; out = FPU_MUL_S(FPU_DIV_S(v, f32(0x45800000u)), f32(rd32(m, obj + 0x500u))); break;
        case 2: at = part + 0x3B4u; out = FPU_MUL_S(FPU_DIV_S(v, f32(0x45800000u)), f32(rd32(m, obj + 0x504u))); break;
        case 3: at = part + 0x3C0u; out = FPU_DIV_S(v, f32(0x42000000u)); break;
        case 4: at = part + 0x3C4u; out = FPU_DIV_S(v, f32(0xC2000000u)); break;
        default: at = part + 0x3C8u; out = FPU_DIV_S(v, f32(0xC2000000u)); break;
        }
        std::memcpy(&st.bits, &out, 4);
        return kDone;
    }

    void setByName(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (g_mode == 0 || ctx->pc != 0x25ED60u)
        {
            sub_0025ED60_0x25ed60(rdram, ctx, runtime);
            return;
        }
        const uint32_t ra = GPR_U32(ctx, 31), obj = GPR_U32(ctx, 4);
        Store st;
        const int r = plan(rdram, ctx, st);
        ++g_count[r];
        if (g_stats)
        {
            static uint64_t calls = 0;
            if ((++calls & 0x3FFFFu) == 0u)
                std::fprintf(stderr, "[anim-native] names: native %llu | Scale %llu TexAlpha %llu AddColor %llu PolCol %llu Life %llu | init %llu index %llu part %llu type %llu other %llu | compares native %llu own %llu\n",
                             (unsigned long long)g_count[0], (unsigned long long)g_count[1], (unsigned long long)g_count[2], (unsigned long long)g_count[3], (unsigned long long)g_count[4], (unsigned long long)g_count[5],
                             (unsigned long long)g_count[6], (unsigned long long)g_count[7], (unsigned long long)g_count[8], (unsigned long long)g_count[9], (unsigned long long)g_count[10], (unsigned long long)g_cmp, (unsigned long long)g_cmpOwn);
        }
        if (r != kDone || g_mode == 2)
        {
            sub_0025ED60_0x25ed60(rdram, ctx, runtime);
            if (r == kDone && ctx->pc == ra)
            {
                checked();
                const uint32_t game = st.size == 4u ? rd32(rdram, st.at) : rdram[st.at];
                if (game != st.bits)
                    note("value", obj, st.at, st.bits, game);
                if (st.at2 != 0u && rdram[st.at2] != st.byte2)
                    note("visible", obj, st.at2, st.byte2, rdram[st.at2]);
            }
            return;
        }
        std::memcpy(rdram + st.at, &st.bits, st.size);
        if (st.at2 != 0u)
            rdram[st.at2] = st.byte2;
        ctx->pc = ra;
    }

    void apply(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("PS2X_ANIM_NATIVE"); e && e[0] >= '0' && e[0] <= '2')
            g_mode = e[0] - '0';
        if (const char *e = std::getenv("PS2X_ANIM_STATS"); e && e[0] == '1')
            g_stats = true;
        const bool a = runtime.replaceFunction(0x261540u, &stringCompare), b = runtime.replaceFunction(0x25ED60u, &setByName);
        std::fprintf(stderr, "[anim-native] animated values by name: %s%s\n", a && b ? "native" : "FAILED",
                     g_mode == 0 ? " (off: PS2X_ANIM_NATIVE=0)" : g_mode == 2 ? " (check: both, compared)" : "");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc animated values", "", 0u, 0u, &apply)
