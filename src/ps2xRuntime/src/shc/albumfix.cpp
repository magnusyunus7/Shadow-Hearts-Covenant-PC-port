// claude-albumfix: the game's two ways of reading the screen back into memory, done directly.
//
// 1. sceGsExecStoreImage (0x2011E8, a runtime stub): the ring backgrounds and the menu. The stub sends the
//    request as a GIF DMA from the game thread at once; the half-size scene the game draws first goes through
//    the VU1 worker, so the copy could come before that draw (old block contents, noise). The port also drops a
//    GIF DMA while the DMA controller is off and parks it while PATH3 is masked, which gave nothing back. Here:
//    wait for the VU1 worker and all queued drawing, send the same request to the GS, read the result.
//    PS2X_STORE_DIRECT=0 = the stub as before.
// 2. A second copy of the SDK function at 0x35A7D0 (Anastasia's album takes its photo with it). It reads the
//    screen through VIF1: a VIF1 DMA with the request, then VIF1 to memory (D1_CHCR=0x100). The port has no
//    VIF1 read direction and ran the destination buffer's old contents as VIF1 commands (stray unpacks, micro
//    programs, GIF packets, MSKPATH3): garbled rings or a black screen after the album. Here: the request
//    (BITBLTBUF/TRXPOS/TRXREG from the game's struct) goes to the GS and the result into the buffer.
//    PS2X_STORE_READBACK=0 = the game's own code as before.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "Stubs/GS.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

void sub_0035A7D0_0x35a7d0(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime); // the game's own readback

namespace
{
    constexpr uint32_t kRam = 32u * 1024u * 1024u;
    bool envOff(const char *name) { const char *e = std::getenv(name); return e && e[0] == '0'; }

    // GIF A+D packet: BITBLTBUF, TRXPOS, TRXREG, FINISH, TRXDIR=1 (local to host)
    void sendStoreRequest(PS2Runtime *runtime, uint64_t bitblt, uint64_t trxpos, uint64_t trxreg)
    {
        alignas(16) uint64_t q[10];
        q[0] = 4ull | (1ull << 15) | (1ull << 60); q[1] = 0xEull;
        q[2] = bitblt; q[3] = 0x50ull;
        q[4] = trxpos; q[5] = 0x51ull;
        q[6] = trxreg; q[7] = 0x52ull;
        q[8] = 1ull; q[9] = 0x53ull;
        runtime->gs().processGIFPacket(reinterpret_cast<const uint8_t *>(q), sizeof(q));
    }

    void waitForDrawing(PS2Runtime *runtime)
    {
        runtime->gs().consumeLocalToHostBytes(nullptr, 0u); // VU1 worker and all queued drawing
        runtime->memory().processPendingTransfers();         // the game's own queued GIF DMA
    }

    // sceGsExecStoreImage(const sceGsStoreImage *img, u_long128 *dst)
    void execStore(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static const bool on = !envOff("PS2X_STORE_DIRECT");
        const uint32_t a0 = GPR_U32(ctx, 4) & 0x1FFFFFFu, dst = GPR_U32(ctx, 5) & 0x1FFFFFFu;
        struct { uint16_t x, y, w, h, vram; uint8_t vw, psm; } i{};
        if (a0 + sizeof(i) <= kRam)
            std::memcpy(&i, rdram + a0, sizeof(i));
        const uint32_t bpp = i.psm == 0 ? 4u : i.psm == 1 ? 3u : i.psm == 2 || i.psm == 10 ? 2u : 1u;
        const uint64_t bytes = uint64_t(i.w) * i.h * bpp;
        if (!on || !i.w || !i.h || uint64_t(dst) + bytes > kRam)
        {
            ps2_stubs::sceGsExecStoreImage(rdram, ctx, runtime);
            return;
        }
        ctx->pc = GPR_U32(ctx, 31);
        waitForDrawing(runtime);
        const uint64_t fbw = i.vw ? i.vw : (uint64_t(i.w) + 63u) / 64u;
        sendStoreRequest(runtime,
                         (uint64_t(i.vram) & 0x3FFFu) | ((fbw & 0x3Fu) << 16) | ((uint64_t(i.psm) & 0x3Fu) << 24),
                         (uint64_t(i.x) & 0x7FFu) | ((uint64_t(i.y) & 0x7FFu) << 16),
                         (uint64_t(i.h) << 32) | uint64_t(i.w));
        runtime->gs().consumeLocalToHostBytes(rdram + dst, uint32_t(bytes));
        SET_GPR_U32(ctx, 2, 0u);
    }

    // 0x35A7D0(req): +0x20 BITBLTBUF, +0x30 TRXPOS, +0x40 TRXREG, +0x70 whole qwords, +0x74 qwords to drop,
    // +0x78 qwords more, +0x7C bytes of a last partial qword, +0x80 buffer object (data pointer at +4).
    void vifReadback(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        static const bool on = !envOff("PS2X_STORE_READBACK");
        static unsigned logged = 0;
        const uint32_t p = GPR_U32(ctx, 4) & 0x1FFFFFFu;
        uint64_t bitblt = 0, trxpos = 0, trxreg = 0;
        uint32_t f[5] = {}, dstRaw = 0;
        bool ok = on && p + 0x88u <= kRam;
        if (ok)
        {
            std::memcpy(&bitblt, rdram + p + 0x20u, 8); std::memcpy(&trxpos, rdram + p + 0x30u, 8);
            std::memcpy(&trxreg, rdram + p + 0x40u, 8); std::memcpy(f, rdram + p + 0x70u, sizeof(f));
            const uint32_t obj = f[4] & 0x1FFFFFFu;
            ok = f[4] != 0u && obj + 8u <= kRam;
            if (ok) std::memcpy(&dstRaw, rdram + obj + 4u, 4);
        }
        const uint32_t qwc = f[0], drop = f[1], rem = f[2], tail = f[3], dst = dstRaw & 0x1FFFFFFu;
        const uint64_t bytes = (uint64_t(qwc) + rem) * 16u;
        ok = ok && dstRaw != 0u && bytes != 0u && uint64_t(dst) + bytes + 16u <= kRam && tail <= 16u && drop <= 4096u;
        if (!ok)
        {
            if (on && logged++ < 20u)
                std::fprintf(stderr, "[albumfix] screen readback request at %08x not understood, left to the game's code\n", p);
            sub_0035A7D0_0x35a7d0(rdram, ctx, runtime);
            return;
        }
        ctx->pc = GPR_U32(ctx, 31);
        waitForDrawing(runtime);
        sendStoreRequest(runtime, bitblt, trxpos, trxreg);
        const uint32_t got = runtime->gs().consumeLocalToHostBytes(rdram + dst, uint32_t(bytes));
        uint8_t tmp[16];
        if (tail)
        {   // the game's code stores these bytes at dst + qwc + rem (not times 16); kept as it is
            runtime->gs().consumeLocalToHostBytes(tmp, 16u);
            std::memcpy(rdram + dst + qwc + rem, tmp, tail);
        }
        for (uint32_t k = 0; k < drop; ++k)
            runtime->gs().consumeLocalToHostBytes(tmp, 16u);
        if (logged++ < 20u)
            std::fprintf(stderr, "[albumfix] screen readback %ux%u psm %u -> %08x: %u of %u bytes\n",
                         unsigned(trxreg & 0xFFFu), unsigned((trxreg >> 32) & 0xFFFu), unsigned((bitblt >> 24) & 0x3Fu),
                         dst, got, unsigned(bytes));
    }

    void apply(PS2Runtime &runtime)
    {
        const bool a = runtime.replaceFunction(0x2011E8u, &execStore);
        const bool b = runtime.replaceFunction(0x35A7D0u, &vifReadback);
        std::fprintf(stderr, "[albumfix] screen copies sent to the GS directly: %s%s; VIF1 screen readback (album photo) done directly: %s%s\n",
                     a ? "on" : "FAILED", envOff("PS2X_STORE_DIRECT") ? " (off: PS2X_STORE_DIRECT=0)" : "",
                     b ? "on" : "FAILED", envOff("PS2X_STORE_READBACK") ? " (off: PS2X_STORE_READBACK=0)" : "");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc screen readback", "", 0u, 0u, &apply)
