// claude-syncpath: sceGsSyncPath(0) without draining the VIF1/VU1/GIF worker.
//
// The game calls sceGsSyncPath(0, 0) (wrapper at 0x200D90) from its frame loop (0x409CC0) and
// its draw code to wait until DMA, VIF1 and the GIF are idle. The runtime stub answers from
// D1/D2_CHCR, VIF1_STAT and GIF_STAT. The port signals DMA completion at the kick and never sets
// the GIF_STAT path-active bits (0xC00) the stub tests, so the answer is always "idle" at once -
// but reading GIF_STAT makes the MTVU build wait until the worker has finished everything queued
// (the read reports the PATH3 mask, which the worker owns). In battles that wait is 35-60% of the
// game thread's time while the worker itself is only 50-70% busy: the game's CPU work and the
// VU1/GS work run one after the other instead of side by side.
// This replacement gives the same answer without that wait. Data for queued work was copied when
// it was kicked, every later access to worker-owned state still syncs on its own, and the EE stays
// at most PS2X_MTVU_AHEAD vblanks ahead of the worker, so the guest observes the same values;
// only the host timing changes.
// sceGsSyncPath with other modes (non-blocking status) goes to the original stub.
// PS2X_SHC_SYNCPATH_NOWAIT=0 turns it off.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "Stubs/GS.h"
#include <cstdio>
#include <cstdlib>

namespace
{
    constexpr uint32_t kSyncPathWrapper = 0x200D90u;

    void syncPathNoWait(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        ctx->pc = GPR_U32(ctx, 31);
        if (GPR_U32(ctx, 4) != 0u)
        {
            ps2_stubs::sceGsSyncPath(rdram, ctx, runtime);
            return;
        }
        auto &mem = runtime->memory();
        mem.processPendingTransfers();
        // Same tests as the stub, minus GIF_STAT; none of these reads waits for the worker.
        const bool busy = (mem.readIORegister(0x10009000u) & 0x100u) != 0u ||
                          (mem.readIORegister(0x1000A000u) & 0x100u) != 0u ||
                          (mem.readIORegister(0x10003C00u) & 0x1F000003u) != 0u;
        if (busy)
        {
            // Not expected in this port; let the original stub wait it out exactly as before.
            ps2_stubs::sceGsSyncPath(rdram, ctx, runtime);
            return;
        }
        SET_GPR_S32(ctx, 2, 0);
    }

    void apply(PS2Runtime &runtime)
    {
        const char *v = std::getenv("PS2X_SHC_SYNCPATH_NOWAIT");
        if (v && v[0] == '0')
        {
            std::fprintf(stderr, "[syncpath] off (PS2X_SHC_SYNCPATH_NOWAIT=0)\n");
            return;
        }
        const bool ok = runtime.replaceFunction(kSyncPathWrapper, &syncPathNoWait);
        std::fprintf(stderr, "[syncpath] sceGsSyncPath without worker drain %s\n", ok ? "on" : "FAILED to install");
    }
}

PS2_REGISTER_GAME_OVERRIDE("shc sceGsSyncPath no worker drain", "", 0u, 0u, &apply)
