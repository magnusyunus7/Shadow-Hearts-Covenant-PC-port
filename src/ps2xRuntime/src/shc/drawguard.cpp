// claude-nullcall: something that no longer exists must not be drawn.
//
// Everything the game draws hangs in 16 lists ("layers") of the draw manager at 0x45A200. Once per frame 0x223670 goes
// through them and 0x223790 calls each object's own draw function (vtable at +0x10, entry +0xC). An object has to leave
// the lists (0x223900) before it is deleted; the base destructor 0x223080 looks whether it did and then ignores the
// answer. There is a way to miss it: while the command ring of a battle is open, the task 0x3EFD20 keeps the heads of
// layers 0..10 to itself and leaves the lists empty. An object deleted in that time is not found by 0x223900, and when
// the ring closes the old heads come back with it. Nothing happens until its memory is used again; then the draw
// function is whatever lies there. Address 0 stops the game's main thread for good (seen once, layer 1, in a battle).
//
// 1. Base destructor: the object counts the lists it is in (+0xC, bits 5-7). Not 0 = take it out, hidden lists included.
// 2. Before drawing: a node whose object has no draw function is taken out, and the log says what is known about it.
// PS2X_DRAW_GUARD=0     the game's own code (messages stay, "would")
// PS2X_DRAW_GUARD_TEST=<n>  a test: from the n-th drawn frame on, once, as soon as layer 1 is in use, an empty object is
//                       put in front of it. With PS2X_DRAW_GUARD=0 this is the freeze.
#include "drawguard.h"
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <cstdlib>

void sub_00223080_0x223080(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
void sub_00223670_0x223670(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);

namespace
{
    using namespace drawguard;
    constexpr uint32_t kDestroy = 0x223080u, kDrawAll = 0x223670u;
    struct Gone { uint32_t obj, from, frame; };
    Gone g_gone[1024] = {}; // the last objects deleted; only read when something is wrong
    uint32_t g_goneNext = 0u, g_frame = 0u, g_test = 0u;
    uint64_t g_late = 0u, g_dead = 0u;
    bool g_on = true;

    bool say(uint64_t n) { return n <= 20u || (n & (n - 1u)) == 0u; }

    void destroy(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t obj = GPR_U32(ctx, 4);
        if (ctx->pc == kDestroy && address(obj))
        {
            const uint32_t from = GPR_U32(ctx, 31) - 8u;
            g_gone[g_goneNext++ & 1023u] = {obj, from, g_frame};
            if (const uint32_t lists = rdram[(obj + 0xCu) & 0x1FFFFFFu] >> 5; lists != 0u)
            {
                uint32_t layers = 0u, where = kNoLayer, live = 0u, hidden = 0u;
                const uint32_t heads = hiddenHeads(rdram, layers);
                if (g_on)
                {
                    live = remove(rdram, kHeads, kLayers, obj, where);
                    if (heads != 0u)
                        hidden = remove(rdram, heads, layers, obj, where);
                }
                if (say(++g_late))
                    std::fprintf(stderr, "[draw-guard] frame %u: object %08x deleted at %08x while in %u list(s), layers hidden: %s; %s %u shown, %u hidden, layer %d (%llu so far)\n",
                                 g_frame, obj, from, lists, heads ? "yes" : "no", g_on ? "taken out:" : "left in, off:", live, hidden,
                                 where == kNoLayer ? -1 : static_cast<int>(where), static_cast<unsigned long long>(g_late));
            }
        }
        sub_00223080_0x223080(rdram, ctx, runtime);
    }

    void report(const uint8_t *rdram, uint32_t layer, uint32_t node, uint32_t obj)
    {
        std::fprintf(stderr, "[draw-guard] frame %u: layer %u node %08x object %08x has no draw function, %s (%llu so far)\n",
                     g_frame, layer, node, obj, g_on ? "taken out" : "left in (off)", static_cast<unsigned long long>(g_dead));
        if (!address(obj) || obj < 0x100040u || obj >= 0x1FFFFC0u)
            return;
        for (uint32_t a = obj - 0x20u; a < obj + 0x40u; a += 16u)
            std::fprintf(stderr, "[draw-guard]   %08x: %08x %08x %08x %08x\n", a, get(rdram, a), get(rdram, a + 4u), get(rdram, a + 8u), get(rdram, a + 12u));
        bool known = false;
        for (uint32_t k = 1u; k <= 1024u && k <= g_goneNext; ++k)
        {
            const Gone &g = g_gone[(g_goneNext - k) & 1023u];
            if (g.obj != obj)
                continue;
            std::fprintf(stderr, "[draw-guard]   deleted in frame %u at %08x\n", g.frame, g.from);
            known = true;
        }
        if (!known)
            std::fprintf(stderr, "[draw-guard]   not among the last %u deleted objects: overwritten while alive, or deleted long ago\n", g_goneNext < 1024u ? g_goneNext : 1024u);
    }

    void drawAll(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (ctx->pc == kDrawAll)
        {
            ++g_frame;
            if (const uint32_t first = get(rdram, kHeads + 12u); g_test != 0u && g_frame >= g_test && address(first))
            {
                g_test = 0u;
                if (const uint32_t p = runtime->guestMalloc(0x40u); p != 0u)
                {
                    std::memset(rdram + (p & 0x1FFFFFFu), 0, 0x40u);
                    put(rdram, p, first);            // the node, in front of layer 1 ...
                    put(rdram, p + 4u, kHeads + 12u);
                    put(rdram, p + 8u, p + 0x10u);   // ... of an empty object
                    put(rdram, first + 4u, p);
                    put(rdram, kHeads + 12u, p);
                    put(rdram, kCounts + 4u, get(rdram, kCounts + 4u) + 1u);
                    std::fprintf(stderr, "[draw-guard] test: frame %u, empty object %08x put into layer 1\n", g_frame, p + 0x10u);
                }
            }
            for (uint32_t l = 0u; l < kLayers; ++l)
            {
                uint32_t link = kHeads + 12u * l;
                for (uint32_t k = 0u; k < kMaxNodes; ++k)
                {
                    const uint32_t node = get(rdram, link);
                    if (node == 0u) break;
                    const uint32_t obj = address(node) ? get(rdram, node + 8u) : 0u;
                    if (drawFunction(rdram, obj) != 0u)
                    {
                        link = node;
                        continue;
                    }
                    if (say(++g_dead))
                        report(rdram, l, node, obj);
                    if (g_on && address(node))
                        unlink(rdram, link, node, l);
                    else if (g_on)
                        put(rdram, link, 0u); // the list itself leads nowhere from here
                    else if (address(node))
                        link = node;
                    else
                        break;
                }
            }
        }
        sub_00223670_0x223670(rdram, ctx, runtime);
    }

    void apply(PS2Runtime &runtime)
    {
        if (const char *e = std::getenv("PS2X_DRAW_GUARD"); e && e[0] == '0')
            g_on = false;
        if (const char *e = std::getenv("PS2X_DRAW_GUARD_TEST"))
            g_test = static_cast<uint32_t>(std::strtoul(e, nullptr, 10));
        const bool ok = runtime.replaceFunction(kDestroy, &destroy) && runtime.replaceFunction(kDrawAll, &drawAll);
        std::fprintf(stderr, "[draw-guard] deleted objects in the draw lists: %s%s\n", ok ? "taken out" : "FAILED", g_on ? "" : " (off: PS2X_DRAW_GUARD=0)");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc draw lists", "", 0u, 0u, &apply)
