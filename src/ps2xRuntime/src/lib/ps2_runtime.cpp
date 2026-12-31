#include "battle_assist.h"
#include "gpu_game.h"
#include <cstdlib>
// claude-gamefast: second declarations next to the originals, so the shared header stays as it is.
#include <cstdint>
struct R5900Context;
#define dispatchGuestBranch dispatchGuestBranchSlow(uint8_t *, R5900Context *, uint32_t, uint32_t, uint32_t, GuestBranchKind, const char *); bool dispatchGuestBranch
#define allocateGuestBlockLocked allocateGuestBlockOld(uint32_t, uint32_t); uint32_t allocateGuestBlockLocked
#define freeGuestBlockLocked freeGuestBlockOld(uint32_t); void freeGuestBlockLocked
#include "ps2_runtime.h"
#undef dispatchGuestBranch
#undef allocateGuestBlockLocked
#undef freeGuestBlockLocked
#include "heap_index.h"
#include "ps2_log.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "game_overrides.h"
#include "ps2_runtime_macros.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ee_scheduler.h"
#include "ThreadNaming.h"
#include "Kernel/Stubs/Audio.h"
#include "Kernel/Stubs/GS.h"
#include "Kernel/Stubs/MPEG.h"
#include "ps2_host_backend.h"
#include "ps2_iop_host.h"
#include "ps2x/iop/iop_subsystem.h"

#include <iostream>
#include <stdexcept>
#include <fstream>
#include <algorithm>
#include <array>
#include <cstring>
#include "runtime/ps2_overlay_banks.h"
#include <limits>
#include <chrono>
#include <cmath>
#include <atomic>
#include <thread>
#include <unordered_map>
#include <sstream>

// claude-robust: an exception on the game thread closed the window without a word to the player.
// Now a "[fatal]" line on stderr and a message box (not when the window was being closed anyway), then as
// before. PS2X_ROBUST_OLD=1 = as before, PS2X_ERROR_BOX=0 = the line without the box.
// (Declared here: raylib's names clash with <windows.h>.)
extern "C" __declspec(dllimport) int __stdcall MessageBoxA(void *, const char *, const char *, unsigned int);
namespace
{
    void robustGameThreadFailed(const char *what, bool stopping)
    {
        const char *old = std::getenv("PS2X_ROBUST_OLD");
        if (old && old[0] == '1')
            return;
        const char *log = std::getenv("SHC_RUN_LOG");
        const char *where = log && *log ? log : "the program's standard error output";
        std::fprintf(stderr, "[fatal] the game stopped on an error (%s); the window closes. Log: %s\n", what, where);
        std::fflush(stderr);
        const char *box = std::getenv("PS2X_ERROR_BOX");
        if (stopping || (box && box[0] == '0'))
            return;
        char text[1024];
        std::snprintf(text, sizeof(text),
                      "The game stopped because of an internal error and has to close.\n\nError: %s\n\nDetails are in the log:\n%s",
                      what, where);
        MessageBoxA(nullptr, text, "Shadow Hearts Covenant - error",
                    0x00000000u /*MB_OK*/ | 0x00000010u /*MB_ICONERROR*/ | 0x00040000u /*MB_TOPMOST*/ |
                        0x00010000u /*MB_SETFOREGROUND*/);
    }
}

namespace ps2x_prof { void start(void *gameThreadNativeHandle); }

// MTVU worker (PS2_MEMORY.cpp, PS2X_MTVU) and GS sync (GS_FRONTEND.cpp).
bool ps2x_mtvuOnWorkerThread();
uint32_t ps2x_mtvuJobVu0Fbrst();
void ps2x_mtvuNoteVu1StopBits(uint32_t bits);
void ps2x_mtvuSetEeFbrstProvider(uint32_t (*fn)(void *), void *user);
void ps2x_mtvuShutdown();
void ps2x_mtvuSync(int reason);
void ps2x_gsSyncAll();
void ps2x_gsfrontSetPacketFn(void (*fn)(void *, const uint8_t *, uint32_t), void *user); // PS2_MEMORY.cpp
bool ps2x_gsfrontQueuePacket(const uint8_t *data, uint32_t size);                         // PS2_MEMORY.cpp
// Number of EE safe-point suspensions taken so far (generated code returns to the scheduler
// after each one). dispatchGuestBranch uses it to tell "callee finished" from "callee paused".
static thread_local uint64_t g_eeSuspendCount = 0u;
// claude-heaphint (see patch_hint.py): no guest heap block below g_heapHint is free. Guarded by
// m_guestHeapMutex.
static size_t g_heapHint = 0u;
// claude-gamefast (patch_gamefast.py). Guarded by m_guestHeapMutex.
static GuestHeapIndex g_heapIndex;
static int heapIndexMode()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_INDEX");
        const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
        std::fprintf(stderr, "[heap-index] guest malloc looks at %s (PS2X_GUEST_HEAP_INDEX=%d)\n",
                     m == 0 ? "all blocks" : (m == 2 ? "free blocks only, checked" : "free blocks only"), m);
        return m;
    }();
    return mode;
}
static void heapIndexCheck(bool same, const char *what, uint32_t a, uint32_t b)
{
    static uint64_t checks = 0u, bad = 0u;
    ++checks;
    if (!same && ++bad <= 20u)
        std::fprintf(stderr, "[heap-index] check MISMATCH %s %08x %08x\n", what, a, b);
    if ((checks & (checks - 1u)) == 0u && checks >= 1024u)
        std::fprintf(stderr, "[heap-index] check %llu calls, %llu differ, %zu free blocks\n", static_cast<unsigned long long>(checks),
                     static_cast<unsigned long long>(bad), g_heapIndex.freeAddr.size());
}

// F9 snapshots are numbered: PS2X_GSDUMP=<folder>\gs.bin -> gs_1.bin, gs_2.bin, ... (plus .txt/.vu1/.ram/.gif).
static uint32_t g_gsDumpIndex = 0u;
// Set by the PS2X_AUTODUMP frame monitor (Stubs/GS.cpp); handled like pressing F9.
std::atomic<bool> g_ps2xAutoDumpRequest{false};
extern uint32_t g_ps2xFrameNo; // display flips so far (Stubs/GS.cpp)
// Function-entry hook declared in ps2_log.h (null unless a diagnostic installs one). It lets
// per-function diagnostics change without recompiling the generated game code.
namespace ps2_log
{
    void (*g_ps2xFnEntryHook)(const char *name) = nullptr;
}
static std::string ps2xGsDumpName(const char *base)
{
    std::string path(base);
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    const std::string suffix = "_" + std::to_string(g_gsDumpIndex == 0u ? 1u : g_gsDumpIndex);
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        path.insert(dot, suffix);
    else
        path += suffix;
    return path;
}
namespace ps2x_watch { void arm(uint8_t *rdram, uint8_t *vram); }
void ps2x_gifCaptureStart(const char *path, uint32_t packets);
void ps2x_spu2Mix(int16_t *out, unsigned frames);
extern std::atomic<long long> g_ps2xMcWriteMs; // claude-safety (MemoryCard.cpp)
void ps2x_gifHistoryWrite(const std::string &base);

namespace ps2_stubs
{
    void resetSifState();
}

#define ELF_MAGIC 0x464C457F // "\x7FELF" in little endian
#define ET_EXEC 2            // Executable file
#define EM_MIPS 8            // MIPS architecture
#define PT_LOAD 1            // Loadable segment

static constexpr int FB_WIDTH = 640;
static constexpr int FB_HEIGHT = 512;
static constexpr int DEFAULT_DISPLAY_HEIGHT = 448;
static constexpr uint32_t DEFAULT_FB_SIZE = FB_WIDTH * FB_HEIGHT * 4;
static constexpr uint32_t DEFAULT_FB_ADDR = (PS2_RAM_SIZE - DEFAULT_FB_SIZE - 0x10000u);
#if defined(PLATFORM_VITA)
static constexpr int HOST_WINDOW_WIDTH = 960;
static constexpr int HOST_WINDOW_HEIGHT = 544;
#else
static constexpr int HOST_WINDOW_WIDTH = FB_WIDTH;
static constexpr int HOST_WINDOW_HEIGHT = DEFAULT_DISPLAY_HEIGHT;
#endif
struct ElfHeader
{
    uint32_t magic;
    uint8_t elf_class;
    uint8_t endianness;
    uint8_t version;
    uint8_t os_abi;
    uint8_t abi_version;
    uint8_t padding[7];
    uint16_t type;
    uint16_t machine;
    uint32_t version2;
    uint32_t entry;
    uint32_t phoff;
    uint32_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct ProgramHeader
{
    uint32_t type;
    uint32_t offset;
    uint32_t vaddr;
    uint32_t paddr;
    uint32_t filesz;
    uint32_t memsz;
    uint32_t flags;
    uint32_t align;
};

namespace
{
    const char *battleExitCapturePath()
    {
        static const char *path = std::getenv("PS2X_SHC_BATTLE_EXIT_CAPTURE");
        return path && *path ? path : nullptr;
    }

    struct BattleExitEdge
    {
        uint32_t from, to, a0, a1, frame;
    };

    thread_local std::array<BattleExitEdge, 1024> battleExitEdges{};
    thread_local size_t battleExitNext = 0;
    thread_local size_t battleExitCount = 0;

    void observeBattleExit(const uint8_t *rdram, const R5900Context &ctx,
                           uint32_t source, uint32_t target, bool indirect)
    {
        const bool overlayCall = target >= 0x45ea80u && target < 0x6e8480u;
        const bool battleSource = source >= 0x45ea80u && source < 0x6e8480u;
        if (!(overlayCall && (indirect || !battleSource)) &&
            source != 0x409248u && source != 0x4092bcu)
            return;
        if (!shc_battle_assist::activeBattle(rdram))
            return;

        const BattleExitEdge last = battleExitEdges[
            (battleExitNext + battleExitEdges.size() - 1u) % battleExitEdges.size()];
        if (last.from == source && last.to == target && g_ps2xFrameNo - last.frame < 30u)
            return;
        battleExitEdges[battleExitNext] = {source, target,
            static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[4])),
            static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[5])), g_ps2xFrameNo};
        battleExitNext = (battleExitNext + 1u) % battleExitEdges.size();
        battleExitCount = std::min(battleExitCount + 1u, battleExitEdges.size());
    }

    void saveBattleExit(PS2Memory &memory, const EeScheduler &scheduler, const R5900Context &ctx)
    {
        const char *path = battleExitCapturePath();
        if (!path || battleExitCount == 0)
            return;

        const auto *ram = memory.getRDRAM();
        const uint32_t actorBase = shc_battle_assist::activeBattle(ram);
        std::fprintf(stderr, "[battle-exit] frame=%u overlay=%08x/%u actors=%08x pc=%08x\n",
                     g_ps2xFrameNo, shc_battle_assist::read<uint32_t>(ram, 0x45ea80u),
                     shc_battle_assist::read<uint32_t>(ram, 0x45ea84u), actorBase, ctx.pc);
        for (const auto &t : scheduler.snapshot().threads)
            std::fprintf(stderr, "[battle-exit:thread] id=%d state=%u wait=%u/%d pc=%08x "
                                 "ra=%08x sp=%08x entry=%08x invocation=%d\n",
                         t.id, static_cast<unsigned>(t.status), static_cast<unsigned>(t.waitReason),
                         t.waitId, t.pc, t.ra, t.sp, t.entry, t.topInvocationKind);
        if (actorBase)
        {
            for (uint32_t i = 0; i < shc_battle_assist::kActorCount; ++i)
            {
                const uint32_t actor = actorBase + i * shc_battle_assist::kActorStride;
                std::fprintf(stderr, "[battle-exit:actor] slot=%u flags=%02x/%02x hp=%d/%d\n",
                             i, ram[actor + 0xb0], ram[actor + 0xb4],
                             shc_battle_assist::read<int32_t>(ram, actor + 0x130),
                             shc_battle_assist::read<int32_t>(ram, actor + 0x12c));
            }
        }

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        const uint32_t header[] = {0x31584542u, static_cast<uint32_t>(PS2_RAM_SIZE),
            static_cast<uint32_t>(sizeof(ctx)), static_cast<uint32_t>(sizeof(BattleExitEdge)),
            static_cast<uint32_t>(battleExitCount)};
        file.write(reinterpret_cast<const char *>(header), sizeof(header));
        file.write(reinterpret_cast<const char *>(&ctx), sizeof(ctx));
        for (size_t i = 0; i < battleExitCount; ++i)
        {
            const auto &edge = battleExitEdges[
                (battleExitNext + battleExitEdges.size() - battleExitCount + i) % battleExitEdges.size()];
            file.write(reinterpret_cast<const char *>(&edge), sizeof(edge));
        }
        file.write(reinterpret_cast<const char *>(ram), PS2_RAM_SIZE);
        file.close();
        std::fprintf(stderr, "[battle-exit] %s %s edges=%zu\n",
                     file ? "captured" : "capture failed", path, battleExitCount);
    }

    constexpr uint32_t kGuestHeapDefaultBase = 0x00100000u;
    constexpr uint32_t kFusionStableFrames = 30u;

    struct FusionRecovery
    {
        uint32_t battle = 0;
        uint32_t actor = 0;
        uint32_t model = 0;
        uint32_t frame = 0;
    };
    thread_local FusionRecovery fusionRecovery;

    // claude-fusion558: actor+0x558 is the head of the actor's effect list. Empty, or only type-20
    // items owned by this actor (the attack's own effect, stalled by the same lost event), counts
    // as finished. PS2X_SHC_ATTACK_RECOVERY_LIST=0 = only an empty list.
    bool onlyOwnAttackEffects(const uint8_t *ram, uint32_t actor, uint32_t index)
    {
        using shc_battle_assist::read;
        static const bool relaxed = []
        {
            const char *v = std::getenv("PS2X_SHC_ATTACK_RECOVERY_LIST");
            return !(v && v[0] == '0');
        }();
        uint32_t item = read<uint32_t>(ram, actor + 0x558);
        if (item == 0u)
            return true;
        if (!relaxed)
            return false;
        for (unsigned n = 0; item != 0u; ++n)
        {
            if (n >= 8u || item < 0x100000u || item > PS2_RAM_SIZE - 0x60u)
                return false;
            if (read<uint32_t>(ram, item + 0x4c) != 20u || read<uint32_t>(ram, item + 0x48) != index)
                return false;
            item = read<uint32_t>(ram, item + 0x3c);
        }
        return true;
    }

    // claude-spellstall: bit 0 of actor+0x3C0 is set on spells (seen 0x61 on a petrify spell).
    bool attackFlagsMatch(uint8_t flags)
    {
        static const bool spells = []
        {
            const char *v = std::getenv("PS2X_SHC_ATTACK_RECOVERY_SPELL");
            return !(v && v[0] == '0');
        }();
        return flags == 0x60u || (spells && flags == 0x61u);
    }

    void recoverFusionAttack(uint8_t *ram, uint32_t battle, uint32_t index)
    {
        using shc_battle_assist::read;
        struct Wait
        {
            uint32_t battle = 0;
            uint32_t model = 0;
            uint32_t since = 0;
            uint32_t last = 0;
            uint16_t progress = 0;
        };
        static thread_local Wait wait;
        if (!battle || battle != shc_battle_assist::activeBattle(ram) ||
            read<uint16_t>(ram, battle + 0x28) != 5 ||
            read<uint16_t>(ram, battle + 0x2a) != 5)
        {
            wait = {};
            return;
        }
        if (index >= shc_battle_assist::kActorCount || index != ram[battle + 0x2c])
            return;

        const uint32_t actor = battle + index * shc_battle_assist::kActorStride;
        const uint32_t model = read<uint32_t>(ram, actor + 0x14c);
        const uint16_t progress = read<uint16_t>(ram, actor + 0x3c6);
        const uint16_t duration = read<uint16_t>(ram, actor + 0x3c4);
        const bool idle = model >= 0x6e8480u && model <= PS2_RAM_SIZE - 0x518u &&
                          read<uint16_t>(ram, model + 0x510) == 1u &&
                          read<uint32_t>(ram, model + 0x514) == 0x616c6469u; // idla
        // Originally only the Fusion attack (command 0x5c) was recovered. Yuri's normal
        // three-hit attack ends in the same state (command 0, last hit event lost, model
        // back to idle), so any attack is recovered unless PS2X_SHC_ATTACK_RECOVERY=0.
        static const bool anyAttack = []
        {
            const char *v = std::getenv("PS2X_SHC_ATTACK_RECOVERY");
            return !(v && v[0] == '0');
        }();
        const uint16_t command = read<uint16_t>(ram, actor + 0x19c);
        if ((command != 0x5cu && !anyAttack) ||
            ram[actor + 0xb8] != 0x0eu || ram[actor + 0xb9] != 2u ||
            !attackFlagsMatch(ram[actor + 0x3c0]) || ram[actor + 0x3c1] != 2u ||
            progress + 1u != duration || !progress || !idle ||
            // The guest stops reading the timer as soon as this flag is set.
            read<uint32_t>(ram, actor + 0xd8) != 1u ||
            read<uint32_t>(ram, actor + 0x500) || !onlyOwnAttackEffects(ram, actor, index) ||
            read<uint32_t>(ram, actor + 0x560))
        {
            wait = {};
            return;
        }
        if (wait.battle != battle || wait.model != model || wait.progress != progress ||
            g_ps2xFrameNo - wait.last > 4u)
        {
            wait = {battle, model, g_ps2xFrameNo, g_ps2xFrameNo, progress};
            return;
        }
        wait.last = g_ps2xFrameNo;
        if (g_ps2xFrameNo - wait.since < kFusionStableFrames)
            return;

        // The motion and effects have finished. Reissue the event that lets
        // the guest consume the final animation tick and resolve the attack.
        ram[actor + 0x3c0] |= 0x04u;
        fusionRecovery = {battle, actor, model, g_ps2xFrameNo};
        wait = {};
        std::fprintf(stderr, "[fusion-recovery] frame=%u actor=%u command=%u animationTick=%u/%u effects=%08x\n",
                     g_ps2xFrameNo, index, command, progress, duration, read<uint32_t>(ram, actor + 0x558));
    }

    void recoverFusionReturnPosition(uint8_t *ram, R5900Context *ctx, uint32_t battle,
                                     uint32_t index)
    {
        using shc_battle_assist::read;
        using shc_battle_assist::store;
        if (!fusionRecovery.battle || battle != fusionRecovery.battle ||
            index >= shc_battle_assist::kActorCount ||
            (GPR_U32(ctx, 2) & 0xffu) != 0u ||
            g_ps2xFrameNo - fusionRecovery.frame < kFusionStableFrames ||
            g_ps2xFrameNo - fusionRecovery.frame > 600u ||
            battle != shc_battle_assist::activeBattle(ram))
            return;
        const uint32_t actor = battle + index * shc_battle_assist::kActorStride;
        if (actor != fusionRecovery.actor || read<uint32_t>(ram, actor + 0x14c) != fusionRecovery.model ||
            read<uint16_t>(ram, battle + 0x28) != 5 || read<uint16_t>(ram, battle + 0x2a) != 5 ||
            ram[actor + 0xb8] != 0x0eu || ram[actor + 0xb9] != 3u ||
            read<uint16_t>(ram, battle + 0x4038) != 0u ||
            read<uint16_t>(ram, battle + 0x403a) < kFusionStableFrames)
            return;

        // The return search repeatedly found no destination. The actor is idle,
        // so allow its current position as the sole candidate.
        const float x = read<float>(ram, actor + 0x160);
        const float z = read<float>(ram, actor + 0x168);
        if (!std::isfinite(x) || !std::isfinite(z))
            return;
        store(ram, battle + 0x403c, x);
        store(ram, battle + 0x4040, z);
        store<uint16_t>(ram, battle + 0x4038, 1u);
        SET_GPR_U32(ctx, 2, 1u);
        fusionRecovery = {};
        std::fprintf(stderr, "[fusion-recovery] frame=%u actor=%u return to current position\n",
                     g_ps2xFrameNo, index);
    }

    const char *fusionReplayPath()
    {
        static const char *path = std::getenv("PS2X_SHC_FUSION_REPLAY");
        return path && *path ? path : nullptr;
    }

    void replayFusion(PS2Runtime &runtime, const char *path)
    {
        using shc_battle_assist::read;
        auto *ram = runtime.memory().getRDRAM();
        std::ifstream file(path, std::ios::binary);
        if (!file.read(reinterpret_cast<char *>(ram), PS2_RAM_SIZE))
            throw std::runtime_error("Incomplete Fusion frame RAM");
        const auto battle = shc_battle_assist::activeBattle(ram);
        if (!battle || read<uint16_t>(ram, battle + 0x28) != 5 ||
            read<uint16_t>(ram, battle + 0x2a) != 5 || ram[battle + 0x2c] >= 12)
            throw std::runtime_error("Fusion capture is outside the attack resolution");
        const auto index = ram[battle + 0x2c];
        const auto actor = battle + index * 0x510u;
        const auto invoke = [&](uint32_t entry, uint32_t second, float delta)
        {
            constexpr uint32_t continuation = 0x409250u;
            R5900Context ctx{};
            ctx.pc = entry;
            ctx.f[12] = delta;
            SET_GPR_U32((&ctx), 4, battle);
            SET_GPR_U32((&ctx), 5, second);
            SET_GPR_U32((&ctx), 28, 0x4479f0u);
            SET_GPR_U32((&ctx), 29, 0x7242f0u);
            SET_GPR_U32((&ctx), 31, continuation);
            for (unsigned step = 0; step < 1000 && ctx.pc != continuation; ++step)
            {
                if (!runtime.hasFunction(ctx.pc))
                    throw std::runtime_error("Fusion replay reached an unregistered guest address");
                runtime.lookupFunction(ctx.pc)(ram, &ctx, &runtime);
            }
            if (ctx.pc != continuation)
                throw std::runtime_error("Fusion replay guest call did not return");
        };
        constexpr uint32_t finalReplayFrame = 240u;
        for (uint32_t frame = 0; frame < finalReplayFrame; ++frame)
        {
            g_ps2xFrameNo = frame;
            {
                uint64_t h = 1469598103934665603ull; // claude-heaphint: RAM hash for build comparisons
                for (size_t k = 0; k < PS2_RAM_SIZE; k += 8)
                {
                    uint64_t w;
                    std::memcpy(&w, ram + k, 8);
                    h = (h ^ w) * 1099511628211ull;
                }
                std::fprintf(stderr, "[fusion:ramhash] frame=%u %016llx\n", frame, static_cast<unsigned long long>(h));
            }
            std::fprintf(stderr, "[fusion:replay] frame=%u mode=%u step=%u flags=%02x/%02x "
                                 "effect=%08x/%08x/%08x timer=%f route=%u/%u\n", frame, ram[actor + 0xb8],
                         ram[actor + 0xb9], ram[actor + 0x3c0], ram[actor + 0x3c1],
                         read<uint32_t>(ram, actor + 0x558), read<uint32_t>(ram, actor + 0x560),
                         read<uint32_t>(ram, actor + 0x568), read<float>(ram, actor + 0x114),
                         read<uint16_t>(ram, battle + 0x4038), read<uint16_t>(ram, battle + 0x403a));
            invoke(0x45f510u, 0u, 0.0f);
            if (frame < kFusionStableFrames && ram[actor + 0xb9] != 2u)
                throw std::runtime_error("Fusion replay advanced before recovery");
            if (read<uint16_t>(ram, battle + 0x28) != 5 ||
                read<uint16_t>(ram, battle + 0x2a) != 5)
            {
                std::fprintf(stderr, "[fusion:resolved] phase=%u step=%u\n",
                             read<uint16_t>(ram, battle + 0x28), read<uint16_t>(ram, battle + 0x2a));
                return;
            }
        }
        throw std::runtime_error("Fusion attack remained stalled");
    }

    const char *gargoyleReplayPath()
    {
        static const char *path = std::getenv("PS2X_SHC_GARGOYLE_REPLAY");
        return path && *path ? path : nullptr;
    }

    void replayGargoyle(PS2Runtime &runtime, const char *path)
    {
        std::ifstream file(path, std::ios::binary);
        uint32_t header[5]{};
        if (!file.read(reinterpret_cast<char *>(header), sizeof(header)) ||
            header[0] != 0x31584542u || header[1] != PS2_RAM_SIZE ||
            header[2] != sizeof(R5900Context) || header[3] != 20u || header[4] > 1024u)
            throw std::runtime_error("Invalid Gargoyle capture");
        file.seekg(sizeof(header) + header[2] + header[3] * header[4]);
        auto *ram = runtime.memory().getRDRAM();
        if (!file.read(reinterpret_cast<char *>(ram), PS2_RAM_SIZE))
            throw std::runtime_error("Incomplete Gargoyle capture");
        const uint32_t battle = shc_battle_assist::activeBattle(ram);
        if (!battle)
            throw std::runtime_error("Gargoyle capture is outside battle");
        runtime.registerFunction(0x238ff0u, [](uint8_t *ram, R5900Context *ctx, PS2Runtime *) {
            const auto base = shc_battle_assist::activeBattle(ram);
            SET_GPR_U32(ctx, 2, shc_battle_assist::read<uint32_t>(ram, base + 0x3c) + 5u);
        });

        const auto invoke = [&](uint32_t entry, uint32_t a0, uint32_t a1, uint32_t a2) {
            R5900Context ctx{};
            ctx.pc = entry;
            SET_GPR_U32((&ctx), 4, a0);
            SET_GPR_S32((&ctx), 5, static_cast<int32_t>(a1));
            SET_GPR_S32((&ctx), 6, static_cast<int32_t>(a2));
            SET_GPR_U32((&ctx), 28, 0x4479f0u);
            SET_GPR_U32((&ctx), 29, 0x7242f0u);
            SET_GPR_U32((&ctx), 31, 0x409250u);
            if (entry == 0x45f510u)
                runtime.dispatchGuestBranch(ram, &ctx, entry, 0x409248u, 0x409250u,
                                            PS2Runtime::GuestBranchKind::IndirectCall, "JALR");
            for (unsigned step = 0; step < 1000 && ctx.pc != 0x409250u; ++step)
            {
                if (!runtime.hasFunction(ctx.pc))
                    throw std::runtime_error("Replay reached an unregistered guest address");
                runtime.lookupFunction(ctx.pc)(ram, &ctx, &runtime);
            }
            if (ctx.pc != 0x409250u)
                throw std::runtime_error("Replay guest call did not return");
            const uint32_t result = GPR_U32((&ctx), 2);
            std::fprintf(stderr, "[replay:return] entry=%08x result=%08x\n", entry, result);
            return result;
        };
        const uint32_t sound = shc_battle_assist::read<uint32_t>(ram, 0x43fd64);
        const auto dumpVoices = [&] {
            for (unsigned i = 0; i < 16; ++i)
            {
                const uint32_t v = sound + 64 * i;
                if (shc_battle_assist::read<uint16_t>(ram, v + 0xc2))
                    std::fprintf(stderr, "[replay:voice] i=%u flags=%02x state=%u/%u handle=%08x\n",
                                 i, ram[v + 0xc0], shc_battle_assist::read<uint16_t>(ram, v + 0xc2),
                                 shc_battle_assist::read<uint16_t>(ram, v + 0xc4),
                                 shc_battle_assist::read<uint32_t>(ram, v + 0xcc));
            }
        };
        dumpVoices();
        const auto invokeCallbackAt = [&](uint32_t frame) {
            g_ps2xFrameNo = frame;
            invoke(0x45f510u, battle, -1u, 0);
            const uint16_t phase = shc_battle_assist::read<uint16_t>(ram, battle + 0x2a);
            std::fprintf(stderr, "[replay:callback] frame=%u phase=%u\n", frame, phase);
            return phase;
        };
        const auto require = [](bool passed) {
            if (!passed)
                throw std::runtime_error("Gargoyle recovery replay did not pass");
        };
        if (shc_battle_assist::read<uint16_t>(ram, battle + 0x2a) == 3)
        {
            require(ram[sound + 0x51c] == 8 && ram[sound + 0x529] == 2);
            require(invokeCallbackAt(0) == 3);
            require(invokeCallbackAt(119) == 3 && ram[sound + 0x51c] == 8);
            require(invokeCallbackAt(120) == 3);
            require(ram[sound + 0x51c] == 0 && ram[sound + 0x4e5] == 0);
            require(ram[sound + 0x529] == 3); // Guest requested the victory cue.
            std::fputs("[replay:end] victory cue requested after stalled fade\n", stderr);
            return;
        }
        require(invoke(0x675e30u, battle, 0, 0) == 1);
        require(invoke(0x636b40u, battle, 0, 0) == 1);
        require(invokeCallbackAt(0) == 0);
        const uint32_t firstHandle = shc_battle_assist::read<uint32_t>(ram, sound + 0xcc);
        shc_battle_assist::store(ram, sound + 0xcc, firstHandle + 0x10000u);
        require(invokeCallbackAt(119) == 0);
        require(shc_battle_assist::read<uint16_t>(ram, sound + 0xc2) == 2);
        require(invokeCallbackAt(120) != 0);
        for (unsigned i = 0; i < 16; ++i)
            require(shc_battle_assist::read<uint16_t>(ram, sound + 0xc2 + i * 64) == 0);
        dumpVoices();
        std::fprintf(stderr, "[replay:end] battle state=%u/%u\n",
                     shc_battle_assist::read<uint16_t>(ram, battle + 0x28),
                     shc_battle_assist::read<uint16_t>(ram, battle + 0x2a));
        require(shc_battle_assist::read<uint16_t>(ram, battle + 0x28) != 21 ||
                shc_battle_assist::read<uint16_t>(ram, battle + 0x2a) != 0);
    }

    constexpr uint32_t kGuestHeapDefaultAlignment = 16u;
    constexpr uint32_t kGuestHeapSafetyPad = 0x1000u;
    // During victory teardown the audio manager may keep returning new handles.
    // Bound the entire wait before recycling the remaining effect voice slots.
    void recoverStalledVictoryAudio(PS2Runtime &runtime, uint8_t *ram,
                                    const R5900Context &ctx, uint32_t battle)
    {
        constexpr uint32_t waitFrames = 120;
        constexpr uint32_t voiceCount = 16;
        constexpr uint32_t voiceStride = 64;
        constexpr uint32_t voiceTable = 0xc0;
        using shc_battle_assist::read;
        struct Watch
        {
            uint32_t sound = 0, battle = 0;
            uint32_t since = 0;
            uint16_t phase = 0;
            bool reported = false;
        };
        static thread_local Watch watch;
        const uint32_t sound = read<uint32_t>(ram, 0x43fd64u);
        const uint32_t actorBytes = shc_battle_assist::kActorStride * shc_battle_assist::kActorCount;
        if (!battle || battle > PS2_RAM_SIZE - actorBytes ||
            battle != shc_battle_assist::activeBattle(ram) ||
            read<uint16_t>(ram, battle + 0x28) != 21 || !sound ||
            sound > PS2_RAM_SIZE - 0x530u ||
            read<uint16_t>(ram, sound + 0x4e2) >= 32u)
        {
            watch = {};
            return;
        }
        const uint16_t phase = read<uint16_t>(ram, battle + 0x2a);
        if (phase != 0 && phase != 3)
        {
            watch = {};
            return;
        }

        bool enemyDefeated = phase == 3; // The guest can deactivate the enemy in phase 3.
        bool partyAlive = false;
        for (uint32_t i = 0; i < shc_battle_assist::kActorCount; ++i)
        {
            const uint32_t actor = battle + i * shc_battle_assist::kActorStride;
            if ((ram[actor + 0xb0] & 3u) != 3u || read<int32_t>(ram, actor + 0x12c) <= 0)
                continue;
            const bool alive = read<int32_t>(ram, actor + 0x130) > 0;
            if ((ram[actor + 0xb4] & 1u) == 0)
                partyAlive |= alive;
            else if (alive)
            {
                watch = {};
                return;
            }
            else
                enemyDefeated = true;
        }
        if (!partyAlive || !enemyDefeated)
        {
            watch = {};
            return;
        }
        if (watch.sound != sound || watch.battle != battle || watch.phase != phase)
        {
            watch = {sound, battle, g_ps2xFrameNo, phase, false};
            if (battleExitCapturePath())
                std::fprintf(stderr, "[battle-victory] frame=%u phase=%u entered audio check\n",
                             g_ps2xFrameNo, static_cast<unsigned>(phase));
        }
        if (g_ps2xFrameNo - watch.since < waitFrames)
            return;

        if (phase == 3)
        {
            if (ram[sound + 0x51c] != 8 || ram[sound + 0x51d] != 1 ||
                ram[sound + 0x529] != 2 || ram[sound + 0x4e5] != 3 ||
                ram[sound + 0x4e6] != 1 || (ram[sound + 0x514] & 0x0eu) != 0)
                return;
            // Match the sound manager's normal completion at 0x38915c and
            // 0x387afc. The game's victory code can now request the next cue.
            ram[sound + 0x4e4] &= 0xfeu;
            ram[sound + 0x4e5] = 0;
            ram[sound + 0x4e6] = 0;
            ram[sound + 0x51c] = 0;
            std::fprintf(stderr, "[battle-victory] frame=%u completed stalled music fade\n",
                         g_ps2xFrameNo);
            return;
        }

        constexpr uint32_t release = 0x38a7f0u;
        if (!runtime.hasFunction(release))
            return;
        uint32_t released = 0;
        for (uint32_t i = 0; i < voiceCount; ++i)
        {
            const uint32_t voice = sound + voiceTable + i * voiceStride;
            const uint16_t state = read<uint16_t>(ram, voice + 2);
            if (state < 1 || state > 4)
                continue;
            R5900Context releaseCtx = ctx;
            releaseCtx.pc = release;
            SET_GPR_U32((&releaseCtx), 4, sound);
            SET_GPR_U32((&releaseCtx), 5, i);
            runtime.lookupFunction(release)(ram, &releaseCtx, &runtime);
            ++released;
        }
        if (released && !watch.reported)
        {
            std::fprintf(stderr, "[battle-victory] frame=%u released %u effect voice slots\n",
                         g_ps2xFrameNo, released);
            watch.reported = true;
        }
    }

    constexpr uint32_t kGuestHeapHardLimit = 0x01F00000u;

    constexpr uint32_t COP0_CAUSE_EXCCODE_MASK = 0x0000007Cu;
    constexpr uint32_t COP0_CAUSE_BD = 0x80000000u;
    constexpr uint32_t COP0_STATUS_EXL = 0x00000002u;
    constexpr uint32_t COP0_STATUS_BEV = 0x00400000u;
    constexpr uint32_t EXCEPTION_VECTOR_GENERAL = 0x80000080u;
    constexpr uint32_t EXCEPTION_VECTOR_TLB_REFILL = 0x80000000u;
    constexpr uint32_t EXCEPTION_VECTOR_BOOT = 0xBFC00200u;

    struct DispatchHistory
    {
        std::array<uint32_t, 64> pcs{};
        uint32_t next = 0u;
        bool wrapped = false;
    };

    thread_local DispatchHistory g_dispatchHistory;


    struct BattleCallbackEvent
    {
        uint32_t source, target, stack, caller, owner, head, current, node, next, table, slot;
        std::array<uint32_t, 8> words;
    };

    struct BattleCallbackHistory
    {
        std::array<BattleCallbackEvent, 128> events{};
        size_t next = 0;
        size_t count = 0;
        bool captured = false;
    };

    const char *battleCallbackCapturePath()
    {
        static const char *path = std::getenv("PS2X_BATTLE_CALLBACK_CAPTURE");
        return path && *path ? path : nullptr;
    }

    thread_local BattleCallbackHistory battleCallbacks;

    void observeBattleCallback(const uint8_t *rdram, const R5900Context &ctx,
                               uint32_t source, uint32_t target)
    {
        if (!rdram || !battleCallbackCapturePath())
            return;
        const auto reg = [&ctx](int index) -> uint32_t {
            return static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[index]));
        };
        const auto read = [rdram](uint32_t base, uint32_t offset) -> uint32_t {
            uint32_t value = 0;
            if (base != 0u && base <= PS2_RAM_SIZE - sizeof(value) &&
                offset <= PS2_RAM_SIZE - sizeof(value) - base)
                std::memcpy(&value, rdram + base + offset, sizeof(value));
            return value;
        };

        BattleCallbackEvent event{};
        event.source = source;
        event.target = target;
        event.stack = reg(29);
        event.caller = read(event.stack, 0x50u);
        event.owner = read(event.stack, 0x70u);
        event.head = read(event.owner, 0u);
        event.current = read(event.owner, 8u);
        event.node = reg(4);
        event.next = read(event.node, 4u);
        event.table = read(event.node, 0x14u);
        event.slot = read(event.table, source == 0x409248u ? 0x0cu : 8u);
        for (uint32_t i = 0; i < event.words.size(); ++i)
            event.words[i] = read(event.node, i * sizeof(uint32_t));

        auto &history = battleCallbacks;
        history.events[history.next] = event;
        history.next = (history.next + 1u) % history.events.size();
        history.count = std::min(history.count + 1u, history.events.size());
    }

    void saveBattleCallbackCapture(const uint8_t *rdram, const R5900Context &ctx)
    {
        const char *path = battleCallbackCapturePath();
        auto &history = battleCallbacks;
        if (!rdram || !path || history.captured)
            return;
        history.captured = true;
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        const uint32_t header[] = {0x31434c42u, static_cast<uint32_t>(PS2_RAM_SIZE),
            static_cast<uint32_t>(sizeof(ctx)), static_cast<uint32_t>(sizeof(BattleCallbackEvent)),
            static_cast<uint32_t>(history.count)};
        if (file)
        {
            file.write(reinterpret_cast<const char *>(header), sizeof(header));
            file.write(reinterpret_cast<const char *>(&ctx), sizeof(ctx));
            for (size_t i = 0; i < history.count; ++i)
            {
                const auto &event = history.events[(history.next + history.events.size() - history.count + i) %
                                                    history.events.size()];
                file.write(reinterpret_cast<const char *>(&event), sizeof(event));
            }
            file.write(reinterpret_cast<const char *>(rdram), PS2_RAM_SIZE);
            file.close();
        }
        const auto &last = history.events[(history.next + history.events.size() - 1u) % history.events.size()];
        std::cerr << "[battle:callback-capture] " << (file ? "saved " : "failed ")
                  << path << " events=" << history.count << std::hex
                  << " caller=0x" << last.caller << " owner=0x" << last.owner
                  << " node=0x" << last.node << " node_vtable=0x" << last.table
                  << " slot=0x" << last.slot << std::dec << std::endl;
    }

    bool computeFileCrc32(const std::string &path, uint32_t &crcOut)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        static const std::array<uint32_t, 256> table = []
        {
            std::array<uint32_t, 256> values{};
            for (uint32_t i = 0; i < values.size(); ++i)
            {
                uint32_t value = i;
                for (uint32_t bit = 0; bit < 8; ++bit)
                {
                    value = (value & 1u) ? (0xEDB88320u ^ (value >> 1u)) : (value >> 1u);
                }
                values[i] = value;
            }
            return values;
        }();

        uint32_t crc = 0xFFFFFFFFu;
        std::array<uint8_t, 16 * 1024> buffer{};
        while (file.good())
        {
            file.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize count = file.gcount();
            for (std::streamsize i = 0; i < count; ++i)
            {
                crc = table[(crc ^ buffer[static_cast<size_t>(i)]) & 0xFFu] ^ (crc >> 8u);
            }
        }
        if (file.bad())
        {
            return false;
        }
        crcOut = ~crc;
        return true;
    }

    void pushDispatchPc(uint32_t pc)
    {
        DispatchHistory &h = g_dispatchHistory;
        h.pcs[h.next] = pc;
        h.next = (h.next + 1u) % static_cast<uint32_t>(h.pcs.size());
        if (h.next == 0u)
        {
            h.wrapped = true;
        }
    }

    std::string formatDispatchHistory()
    {
        const DispatchHistory &h = g_dispatchHistory;
        const uint32_t count = h.wrapped ? static_cast<uint32_t>(h.pcs.size()) : h.next;
        if (count == 0u)
        {
            return "(empty)";
        }

        std::ostringstream oss;
        bool first = true;
        for (uint32_t i = 0u; i < count; ++i)
        {
            const uint32_t idx = (h.next + h.pcs.size() - count + i) % static_cast<uint32_t>(h.pcs.size());
            if (!first)
            {
                oss << " -> ";
            }
            first = false;
            oss << "0x" << std::hex << h.pcs[idx];
        }
        return oss.str();
    }

    uint32_t selectExceptionVector(const R5900Context *ctx, bool tlbRefill)
    {
        if (ctx->cop0_status & COP0_STATUS_BEV)
        {
            return EXCEPTION_VECTOR_BOOT;
        }
        return tlbRefill ? EXCEPTION_VECTOR_TLB_REFILL : EXCEPTION_VECTOR_GENERAL;
    }

    void seedVu0IdleSuccess(R5900Context *ctx)
    {
        if (!ctx)
        {
            return;
        }

        ctx->vu0_clip_flags = 0;
        ctx->vu0_clip_flags2 = 0;
        ctx->vu0_mac_flags = 0;
        ctx->vu0_status = 0;
        ctx->vu0_q = 1.0f;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));
        ctx->vu0_vpu_stat = 0;
        ctx->vu0_vpu_stat2 = 0;
    }

    void copyVu0ContextToState(const R5900Context *ctx, VU1State &state)
    {
        std::memset(&state, 0, sizeof(state));

        for (uint32_t i = 0; i < 32u; ++i)
        {
            _mm_storeu_ps(state.vf[i], ctx->vu0_vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            state.vi[i] = static_cast<int16_t>(ctx->vi[i]);
        }

        _mm_storeu_ps(state.acc, ctx->vu0_acc);
        state.q = ctx->vu0_q;
        state.p = ctx->vu0_p;
        state.i = ctx->vu0_i;
        alignas(16) uint32_t rWords[4]{};
        _mm_storeu_si128(reinterpret_cast<__m128i *>(rWords), _mm_castps_si128(ctx->vu0_r));
        state.r = 0x3F800000u | (rWords[0] & 0x007FFFFFu);
        state.pc = ctx->vu0_pc;
        state.mac = ctx->vu0_mac_flags;
        state.clip = ctx->vu0_clip_flags;
        state.status = ctx->vu0_status;
        state.itop = ctx->vu0_itop;
        state.dBitEnabled = (ctx->vu0_fbrst & (1u << 2)) != 0u;
        state.tBitEnabled = (ctx->vu0_fbrst & (1u << 3)) != 0u;

        state.vf[0][0] = 0.0f;
        state.vf[0][1] = 0.0f;
        state.vf[0][2] = 0.0f;
        state.vf[0][3] = 1.0f;
        state.vi[0] = 0;
    }

    void copyVu0StateToContext(const VU1State &state, R5900Context *ctx)
    {
        for (uint32_t i = 0; i < 32u; ++i)
        {
            ctx->vu0_vf[i] = _mm_loadu_ps(state.vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            ctx->vi[i] = static_cast<uint16_t>(state.vi[i]);
        }

        ctx->vu0_acc = _mm_loadu_ps(state.acc);
        ctx->vu0_q = state.q;
        ctx->vu0_p = state.p;
        ctx->vu0_i = state.i;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int32_t>(state.r)));
        ctx->vu0_mac_flags = state.mac;
        ctx->vu0_clip_flags = state.clip;
        ctx->vu0_clip_flags2 = state.clip;
        ctx->vu0_status = static_cast<uint16_t>(state.status);
        ctx->vu0_itop = state.itop;
        ctx->vu0_pc = state.pc;
        ctx->vu0_tpc = state.pc;
        ctx->vu0_vpu_stat = (ctx->vu0_vpu_stat & 0xFF00u) | (state.stoppedByD ? (1u << 1) : 0u) | (state.stoppedByT ? (1u << 2) : 0u);
        ctx->vu0_vpu_stat2 = 0;

        ctx->vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        ctx->vi[0] = 0;
    }

    void raiseCop0Exception(R5900Context *ctx, uint32_t exceptionCode, bool tlbRefill = false)
    {
        if (ctx->in_delay_slot)
        {
            ctx->cop0_epc = ctx->branch_pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~COP0_CAUSE_EXCCODE_MASK) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK) |
                              COP0_CAUSE_BD;
        }
        else
        {
            ctx->cop0_epc = ctx->pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~(COP0_CAUSE_EXCCODE_MASK | COP0_CAUSE_BD)) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK);
        }

        ctx->cop0_status |= COP0_STATUS_EXL;
        ctx->pc = selectExceptionVector(ctx, tlbRefill);
        ctx->in_delay_slot = false;
    }

    std::filesystem::path normalizeAbsolutePath(const std::filesystem::path &path)
    {
        if (path.empty())
        {
            return {};
        }

#if defined(PLATFORM_VITA)
        const std::string generic = path.generic_string();
        const std::size_t colon = generic.find(':');
        if (colon != std::string::npos && colon != 0u)
        {
            const std::size_t slash = generic.find_first_of("/\\");
            if (slash == std::string::npos || colon < slash)
            {
                return path.lexically_normal();
            }
        }
#endif

        std::error_code ec;
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
        if (ec)
        {
            return path.lexically_normal();
        }
        return absolute.lexically_normal();
    }

    PS2Runtime::IoPaths &runtimeIoPaths()
    {
        static PS2Runtime::IoPaths paths = []()
        {
            PS2Runtime::IoPaths defaults;
            std::error_code ec;
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            defaults.elfDirectory = ec ? std::filesystem::path(".") : cwd.lexically_normal();
            defaults.hostRoot = defaults.elfDirectory;
            defaults.cdRoot = defaults.elfDirectory;
            defaults.mcRoot = defaults.elfDirectory / "mc0";
            return defaults;
        }();

        return paths;
    }

    std::string readGuestPrintableString(const uint8_t *rdram, uint32_t addr, size_t maxLen)
    {
        std::string out;
        if (!rdram || maxLen == 0)
        {
            return out;
        }

        out.reserve(std::min<size_t>(maxLen, 64));
        for (size_t i = 0; i < maxLen; ++i)
        {
            const char ch = static_cast<char>(rdram[(addr + static_cast<uint32_t>(i)) & PS2_RAM_MASK]);
            if (ch == '\0')
            {
                break;
            }
            if (ch >= 0x20 && ch < 0x7F)
            {
                out.push_back(ch);
            }
            else
            {
                out.push_back('.');
            }
        }
        return out;
    }
}

namespace
{
    // claude-steady: even frame pacing (see patch_frames.py). Main thread only.
    struct FramePacer
    {
        using Clock = std::chrono::steady_clock;
        bool on = true;
        // Up to two frames wait for their turn (frames reach this thread about one game frame
        // after their vblank, so the next one often comes before the last one's turn).
        struct Waiting
        {
            std::vector<uint8_t> pixels;
            uint32_t w = 0u, h = 0u;
            Clock::time_point due{}, since{};
        };
        Waiting q[2];
        int qHead = 0, qCount = 0;
        bool hasPending = false;
        uint32_t texW = 0u, texH = 0u;
        Clock::time_point lastArrival{}, lastShown{};
        double interval = 1.0 / 30.0; // recent average time between arriving frames (s)
        double lag = 0.0;             // how late frames reach this thread after their vblank (s)
        // statistics for the [frame:pace] line
        double lastShownDt = -1.0, shownJitterSum = 0.0;
        uint32_t shownJitterN = 0u, held = 0u;

        FramePacer()
        {
            const char *v = std::getenv("PS2X_FRAME_PACE");
            on = !(v && v[0] == '0');
            std::fprintf(stderr, on ? "[frame:pace] even frame pacing on (PS2X_FRAME_PACE=0 = off)\n"
                                    : "[frame:pace] even frame pacing off (PS2X_FRAME_PACE=0)\n");
        }

        // newFrame = false: the same game frame again (a latch without a flip); it does not
        // count as a shown frame for the pacing.
        void show(Texture2D &tex, const std::vector<uint8_t> &pixels, uint32_t w, uint32_t h, Clock::time_point now,
                  bool newFrame = true)
        {
            UpdateTexture(tex, pixels.data());
            texW = w;
            texH = h;
            if (!newFrame)
                return;
            if (lastShown != Clock::time_point{})
            {
                const double dt = std::chrono::duration<double>(now - lastShown).count();
                if (dt < 0.5 && lastShownDt >= 0.0)
                {
                    shownJitterSum += std::fabs(dt - lastShownDt) * 1000.0;
                    ++shownJitterN;
                }
                lastShownDt = dt < 0.5 ? dt : -1.0;
            }
            lastShown = now;
        }

        void showOldest(Texture2D &tex, Clock::time_point now)
        {
            Waiting &f = q[qHead];
            show(tex, f.pixels, f.w, f.h, now);
            qHead ^= 1;
            --qCount;
            hasPending = qCount > 0;
        }

        // With the flip queue (patch_flipq.py) each frame comes with the time of its vblank (src)
        // and is shown at src + lag (lag: up at once, down slowly), so frames are shown with the
        // spacing the game made them. Without src, a frame waits until the average interval
        // (x 0.97) after the one before it.
        void arrive(Texture2D &tex, std::vector<uint8_t> &pixels, uint32_t w, uint32_t h, Clock::time_point now,
                    Clock::time_point src = {})
        {
            if (lastArrival != Clock::time_point{})
            {
                const double dt = std::chrono::duration<double>(now - lastArrival).count();
                if (dt < 0.25)
                    interval += 0.15 * (dt - interval);
            }
            lastArrival = now;
            if (qCount == 2)
                showOldest(tex, now); // no room: the oldest goes now
            Clock::time_point due;
            if (src != Clock::time_point{} && src <= now)
            {
                const double l = std::chrono::duration<double>(now - src).count();
                if (l > 0.1)
                    due = now; // a stall: no waiting
                else
                {
                    lag = l > lag ? l : lag + 0.02 * (l - lag);
                    due = src + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(lag));
                }
            }
            else
            {
                const Clock::time_point base = qCount > 0 ? q[qHead].due : lastShown;
                due = base + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(interval * 0.97));
            }
            Waiting &f = q[(qHead + qCount) & 1];
            f.pixels.swap(pixels);
            f.w = w;
            f.h = h;
            f.due = due;
            f.since = now;
            ++qCount;
            hasPending = true;
            poll(tex, now);
            if (hasPending)
                ++held;
        }

        // Every host frame: show the oldest waiting frame once its turn has come (one per host
        // frame, so each is on screen for at least one).
        void poll(Texture2D &tex, Clock::time_point now)
        {
            if (qCount == 0)
                return;
            const Waiting &f = q[qHead];
            const double waited = std::chrono::duration<double>(now - f.since).count();
            if (now + std::chrono::milliseconds(3) >= f.due || waited >= 0.1)
                showOldest(tex, now);
        }
    };
    FramePacer &framePacer()
    {
        static FramePacer p;
        return p;
    }
}
// claude-steady: flip queue in the GS frontend (patch_flipq.py).
bool ps2x_gsPresentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops);
uint32_t ps2x_gsHeldFlips();
// claude-show (GS_FRONTEND.cpp): number of the newest VBlank picture, 0 without them; waits until there is a newer one than 'after'.
uint64_t ps2x_gsSnapSeq();
uint64_t ps2x_gsShownSeq();
void ps2x_gsWaitSnap(uint64_t after, uint32_t ms);
// claude-swmisc (GS_FRONTEND.cpp): the latched picture; the number goes up when it differs from the one before.
uint64_t ps2x_gsLatchedPicture(uint32_t &width, uint32_t &height, uint32_t &displayFbp, uint32_t &sourceFbp, bool &preferred);
namespace ImGui
{
    int GetFrameCount();
}
namespace
{
    bool showOnNew()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_SHOW_NEW");
            const bool r = !(v && v[0] == '0');
            std::fprintf(stderr, r ? "[frame:show] each new picture is shown once, when it is ready (PS2X_SHOW_NEW=0 = off)\n"
                                   : "[frame:show] the window runs on its own 60 Hz clock (PS2X_SHOW_NEW=0)\n");
            return r;
        }();
        return on;
    }
    // Main thread only.
    struct ShowState
    {
        using Clock = std::chrono::steady_clock;
        bool changed = false;    // UploadFrame put another picture into the texture
        uint64_t seq = 0u;       // the VBlank picture last looked at
        std::vector<uint8_t> shown;
        uint64_t uploaded = 0u; // claude-swmisc: ps2x_gsLatchedPicture's number of the picture in the texture, 0 = none
        Clock::time_point lastChange{}, lastDraw{};
        int width = 0, height = 0;
        bool focused = false, panel = true;
        uint32_t draws = 0u;

        bool inputBefore = false;
        static bool panelInput()
        {
            const Vector2 moved = GetMouseDelta();
            if (moved.x != 0.0f || moved.y != 0.0f || GetMouseWheelMove() != 0.0f)
                return true;
            for (int b = 0; b <= MOUSE_BUTTON_MIDDLE; ++b)
                if (IsMouseButtonDown(b) || IsMouseButtonPressed(b))
                    return true;
            for (int k = KEY_SPACE; k <= KEY_KB_MENU; ++k)
                if (IsKeyDown(k) || IsKeyPressed(k))
                    return true;
            return false;
        }

        bool mustDraw(Clock::time_point now)
        {
            const int w = GetScreenWidth(), h = GetScreenHeight();
            const bool f = IsWindowFocused();
            const bool other = w != width || h != height || f != focused || IsWindowResized();
            width = w;
            height = h;
            focused = f;
            // The open F1 panel: also at each key or mouse input, and at least 20 times a second.
            const bool inputNow = panel && panelInput();
            const bool input = inputNow || inputBefore; // before: for the release
            inputBefore = inputNow;
            return changed || input || other || IsKeyPressed(KEY_F1) || IsKeyPressed(KEY_F11) || now - lastDraw >= std::chrono::milliseconds(panel ? 50 : 200);
        }
        // Until the next picture is ready, or a little more than a VBlank for the keys and the pad.
        void wait(Clock::time_point started)
        {
            const auto limit = started + std::chrono::milliseconds(20);
            const auto sleepTo = [](Clock::time_point t)
            {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(t - Clock::now()).count();
                if (left > 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(left));
            };
            if (ps2x_gsSnapSeq() == 0u)
            {
                sleepTo(started + std::chrono::milliseconds(16));
                return;
            }
            if (ps2x_gsHeldFlips() == 0u)
            {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(limit - Clock::now()).count();
                if (left > 0)
                    ps2x_gsWaitSnap(seq, static_cast<uint32_t>(left));
            }
            // Pictures that come close together still stay on screen for most of a VBlank each.
            if (ps2x_gsHeldFlips() > 0u)
                sleepTo(lastChange + std::chrono::milliseconds(14));
        }
    };
    ShowState g_show;
}

static void UploadFrame(Texture2D &tex, PS2Runtime *rt, uint32_t &outWidth, uint32_t &outHeight)
{
    static uint64_t s_lastPresentationTick = std::numeric_limits<uint64_t>::max();
    static bool s_hasLatchedInitialFrame = false;
    static uint32_t s_lastDisplayFbp = std::numeric_limits<uint32_t>::max();
    static uint32_t s_lastSourceFbp = std::numeric_limits<uint32_t>::max();
    static bool s_lastPreferred = false;
    static uint32_t s_lastWidth = 0u;
    static uint32_t s_lastHeight = 0u;
    static bool s_hasUploadedFrame = false;
    static std::vector<uint8_t> s_scratch;
    static std::vector<uint8_t> s_uploadBuffer(DEFAULT_FB_SIZE, 0u);

    const uint64_t currentTick = rt->eeScheduler().currentVSyncTick();
    const uint64_t snapSeq = showOnNew() ? ps2x_gsSnapSeq() : 0u; // claude-show
    const bool needsLatch = !s_hasLatchedInitialFrame ||
                            (snapSeq != 0u ? snapSeq != g_show.seq : currentTick != s_lastPresentationTick) ||
                            ps2x_gsHeldFlips() > 0u; // claude-steady
    g_show.seq = snapSeq;
    if (needsLatch)
    {
        rt->gs().latchHostPresentationFrame();
        if (const uint64_t shown = snapSeq != 0u ? ps2x_gsShownSeq() : 0u)
            g_show.seq = shown;
        s_lastPresentationTick = currentTick;
        s_hasLatchedInitialFrame = true;
    }
    else if (s_hasUploadedFrame)
    {
        if (framePacer().on) // claude-steady: a waiting frame may be due
        {
            g_show.changed = true;
            framePacer().poll(tex, std::chrono::steady_clock::now());
            outWidth = framePacer().texW ? framePacer().texW : FB_WIDTH;
            outHeight = framePacer().texH ? framePacer().texH : DEFAULT_DISPLAY_HEIGHT;
            return;
        }
        outWidth = (s_lastWidth != 0u) ? s_lastWidth : FB_WIDTH;
        outHeight = (s_lastHeight != 0u) ? s_lastHeight : DEFAULT_DISPLAY_HEIGHT;
        return;
    }

    s_scratch.clear();
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t displayFbp = 0u;
    uint32_t sourceFbp = 0u;
    bool usedPreferredDisplaySource = false;
    // claude-swmisc
    static const bool skipSame = []
    {
        const char *v = std::getenv("PS2X_SHOW_SAME");
        return !(v && v[0] == '0');
    }();
    const uint64_t picture = skipSame && showOnNew() && !framePacer().on
                                 ? ps2x_gsLatchedPicture(width, height, displayFbp, sourceFbp, usedPreferredDisplaySource)
                                 : 0u;
    const bool same = picture != 0u && picture == g_show.uploaded;
    if (!same)
        g_show.uploaded = 0u;
    if (!same && !rt->gs().copyLatchedHostPresentationFrame(s_scratch,
                                                   width,
                                                   height,
                                                   &displayFbp,
                                                   &sourceFbp,
                                                   &usedPreferredDisplaySource))
    {
        Image blank = GenImageColor(FB_WIDTH, FB_HEIGHT, MAGENTA);
        UpdateTexture(tex, blank.data);
        UnloadImage(blank);
        g_show.changed = true;
        g_show.shown.clear();
        outWidth = FB_WIDTH;
        outHeight = DEFAULT_DISPLAY_HEIGHT;
        s_lastWidth = outWidth;
        s_lastHeight = outHeight;
        s_hasUploadedFrame = true;
        return;
    }

    PS2_IF_AGRESSIVE_LOGS({
        static uint32_t s_uploadDebugCount = 0u;
        if (s_uploadDebugCount < 128u ||
            displayFbp != s_lastDisplayFbp ||
            sourceFbp != s_lastSourceFbp ||
            usedPreferredDisplaySource != s_lastPreferred ||
            width != s_lastWidth ||
            height != s_lastHeight)
        {
            std::cout << "[frame:upload] idx=" << s_uploadDebugCount
                      << " tick=" << currentTick
                      << " displayFbp=" << displayFbp
                      << " sourceFbp=" << sourceFbp
                      << " size=" << width << "x" << height
                      << " preferred=" << static_cast<uint32_t>(usedPreferredDisplaySource ? 1u : 0u)
                      << std::endl;
        }
        ++s_uploadDebugCount;
    });
    // claude-steady: with the flip queue, Present() says whether it showed a flip and when its
    // vblank was; else a changed display buffer is a flip.
    bool queueFlip = false;
    std::chrono::steady_clock::time_point queueAt{};
    uint32_t queueLeft = 0u;
    uint64_t queueDrops = 0u;
    const bool queued = ps2x_gsPresentInfo(queueFlip, queueAt, queueLeft, queueDrops);
    const bool steadyFlip = queued ? queueFlip : displayFbp != s_lastDisplayFbp;
    // claude-steady: per-flip statistics (see patch_frames.py).
    static const bool steadyLog = std::getenv("PS2X_FRAME_RATE_LOG") != nullptr;
    if (steadyLog && steadyFlip)
    {
        using Clock = std::chrono::steady_clock;
        static Clock::time_point lastFlip{}, windowStart{};
        static uint64_t lastTick = 0;
        static double lastSpeed = -1.0, lastDt = -1.0, jerkSum = 0.0, jitterSum = 0.0;
        static uint32_t flips = 0, jerkN = 0, jitterN = 0, hist[6] = {};
        const auto now = Clock::now();
        if (lastFlip != Clock::time_point{} && currentTick > lastTick)
        {
            const double dt = std::chrono::duration<double>(now - lastFlip).count();
            const uint64_t dtick = currentTick - lastTick;
            ++flips;
            ++hist[std::min<uint64_t>(dtick, 6u) - 1u];
            if (dt > 0.0 && dt < 0.5)
            {
                const double speed = static_cast<double>(dtick) / (dt * 60.0);
                if (lastSpeed >= 0.0)
                {
                    jerkSum += std::fabs(speed - lastSpeed);
                    ++jerkN;
                }
                if (lastDt >= 0.0)
                {
                    jitterSum += std::fabs(dt - lastDt) * 1000.0;
                    ++jitterN;
                }
                lastSpeed = speed;
                lastDt = dt;
            }
            else
                lastSpeed = lastDt = -1.0;
        }
        if (windowStart == Clock::time_point{})
            windowStart = now;
        if (now - windowStart >= std::chrono::seconds(5))
        {
            std::fprintf(stderr, "[frame:steady] flips %u, vblanks per flip %u/%u/%u/%u/%u/%u, speed jerk %.3f, host jitter %.1f ms\n",
                         flips, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5],
                         jerkN ? jerkSum / jerkN : 0.0, jitterN ? jitterSum / jitterN : 0.0);
            FramePacer &fp = framePacer();
            if (fp.on)
            {
                std::fprintf(stderr, "[frame:pace] shown jitter %.1f ms, frames held %u, interval %.1f ms, lag %.1f ms, flips dropped %llu\n",
                             fp.shownJitterN ? fp.shownJitterSum / fp.shownJitterN : 0.0, fp.held, fp.interval * 1000.0, fp.lag * 1000.0,
                             static_cast<unsigned long long>(queueDrops));
                fp.shownJitterSum = 0.0;
                fp.shownJitterN = fp.held = 0u;
            }
            windowStart = now;
            flips = jerkN = jitterN = 0;
            jerkSum = jitterSum = 0.0;
            std::fill(std::begin(hist), std::end(hist), 0u);
        }
        lastFlip = now;
        lastTick = currentTick;
    }
    if (width != s_lastWidth || height != s_lastHeight || framePacer().on)
        g_show.changed = true;
    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;
    s_lastWidth = width;
    s_lastHeight = height;

    if (!same) // claude-swmisc: else it is in the texture already
        std::fill(s_uploadBuffer.begin(), s_uploadBuffer.end(), 0u);
    if (!same && !s_scratch.empty() && width != 0u && height != 0u)
    {
        const uint32_t copyWidth = std::min<uint32_t>(width, FB_WIDTH);
        const uint32_t copyHeight = std::min<uint32_t>(height, FB_HEIGHT);
        const size_t srcRowBytes = static_cast<size_t>(width) * 4u;
        const size_t dstRowBytes = static_cast<size_t>(FB_WIDTH) * 4u;
        const size_t copyRowBytes = static_cast<size_t>(copyWidth) * 4u;
        for (uint32_t y = 0; y < copyHeight; ++y)
        {
            const size_t srcOffset = static_cast<size_t>(y) * srcRowBytes;
            const size_t dstOffset = static_cast<size_t>(y) * dstRowBytes;
            if (srcOffset + copyRowBytes > s_scratch.size() ||
                dstOffset + copyRowBytes > s_uploadBuffer.size())
            {
                break;
            }
            std::memcpy(s_uploadBuffer.data() + dstOffset, s_scratch.data() + srcOffset, copyRowBytes);
        }
    }

    // claude-steady: frames go through the pacer; while one waits, other latches of the
    // same buffer are not shown (the waiting copy is that buffer already).
    FramePacer &pacer = framePacer();
    if (!pacer.on)
    {
        if (!showOnNew())
            UpdateTexture(tex, s_uploadBuffer.data());
        else if (!same && g_show.shown != s_uploadBuffer) // claude-show
        {
            UpdateTexture(tex, s_uploadBuffer.data());
            g_show.shown.swap(s_uploadBuffer);
            g_show.changed = true;
            g_show.lastChange = std::chrono::steady_clock::now();
        }
        g_show.uploaded = picture; // claude-swmisc: what the texture holds now, uploaded just now or before
    }
    else if (steadyFlip)
        pacer.arrive(tex, s_uploadBuffer, width, height, std::chrono::steady_clock::now(),
                     queued ? queueAt : std::chrono::steady_clock::time_point{});
    else if (!pacer.hasPending)
        pacer.show(tex, s_uploadBuffer, width, height, std::chrono::steady_clock::now(), false);
    if (s_uploadBuffer.size() != DEFAULT_FB_SIZE)
        s_uploadBuffer.assign(DEFAULT_FB_SIZE, 0u); // swapped with an empty pending buffer

    static const bool logFrameRate = std::getenv("PS2X_FRAME_RATE_LOG") != nullptr;
    if (logFrameRate)
    {
        using Clock = std::chrono::steady_clock;
        static auto windowStart = Clock::now();
        static uint64_t firstTick = currentTick;
        static uint32_t uploads = 0u;
        const auto now = Clock::now();
        ++uploads;
        const double seconds = std::chrono::duration<double>(now - windowStart).count();
        if (currentTick < firstTick)
        {
            windowStart = now;
            firstTick = currentTick;
            uploads = 0u;
        }
        else if (seconds >= 5.0)
        {
            std::fprintf(stderr, "[frame:show] window drawn %.1f times a second\n", g_show.draws / seconds);
            g_show.draws = 0u;
            std::fprintf(stderr, "[frame:rate] tick=%llu uploads_per_s=%.2f guest_vblank_per_s=%.2f size=%ux%u\n",
                         static_cast<unsigned long long>(currentTick), uploads / seconds,
                         (currentTick - firstTick) / seconds, width, height);
            windowStart = now;
            firstTick = currentTick;
            uploads = 0u;
        }
    }

    outWidth = width;
    outHeight = height;
    if (pacer.on && pacer.texW != 0u)
    {
        outWidth = pacer.texW;
        outHeight = pacer.texH;
    }
    s_hasUploadedFrame = true;
}

PS2Runtime::PS2Runtime()
{
    m_iopHost = std::make_unique<PS2IopHostAdapter>(*this);
    m_iopSubsystem = std::make_unique<ps2x::iop::IopSubsystem>(*m_iopHost);

    m_eeScheduler = std::make_unique<EeScheduler>(*this);

    // Assign rather than memset: R5900Context's constructor zeroes itself and
    // then applies the COP0 reset values, which a memset here would discard.
    m_cpuContext = R5900Context{};

    // R0 is always zero in MIPS
    m_cpuContext.r[0] = _mm_set1_epi32(0);
    m_cpuContext.vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
    m_cpuContext.vu0_q = 1.0f;
    m_cpuContext.vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));

    // Stack pointer (SP) and global pointer (GP) will be set by the loaded ELF

    m_loadedModules.clear();
    m_guestHeapBlocks.clear();
    g_heapHint = 0u; // claude-heaphint
    m_guestHeapBase = kGuestHeapDefaultBase;
    m_guestHeapEnd = kGuestHeapDefaultBase;
    m_guestHeapLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    m_guestHeapSuggestedBase = kGuestHeapDefaultBase;
    m_guestHeapConfigured = false;
    m_asyncCallbackStackFloor = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    m_asyncCallbackStackTop = PS2_RAM_SIZE;
}

void PS2Runtime::setDebugUiCallbacks(DebugUiCallback initCallback,
                                     DebugUiCallback drawCallback,
                                     DebugUiCallback shutdownCallback,
                                     void *userData)
{
    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }

    m_debugUiInitCallback = initCallback;
    m_debugUiDrawCallback = drawCallback;
    m_debugUiShutdownCallback = shutdownCallback;
    m_debugUiUserData = userData;
}

PS2Runtime::~PS2Runtime()
{
    try
    {
        requestStop();
        m_iopSubsystem.reset();
        m_iopHost.reset();
#if defined(PLATFORM_VITA)
        m_audioBackend.stopAll();
        m_audioBackend.setAudioReady(false);
#else
        if (IsAudioDeviceReady())
        {
            CloseAudioDevice();
            m_audioBackend.setAudioReady(false);
        }
#endif
        if (m_debugUiInitialized && m_debugUiShutdownCallback)
        {
            m_debugUiShutdownCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = false;
        }

        if (IsWindowReady())
        {
            CloseWindow();
        }

        m_loadedModules.clear();
    }
    catch (const std::exception &e)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: unknown" << std::endl;
    }
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModule(std::string_view path, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModule(path, arguments, argumentSize);
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModuleBuffer(guestAddress, arguments, argumentSize);
}

bool PS2Runtime::stopIopModule(int32_t moduleId, int32_t *result)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->stopModule(moduleId, result);
}

ps2x::iop::RpcAbi PS2Runtime::selectIopRpcAbi(const ps2x::iop::RpcAbiRequest &request) const
{
    return m_iopSubsystem->selectRpcAbi(request);
}

bool PS2Runtime::canBindIopRpc(uint32_t sid) const noexcept
{
    return m_iopSubsystem->canBindRpc(sid);
}

ps2x::iop::RpcResult PS2Runtime::handleIopRpc(uint8_t *rdram, R5900Context *ctx, ps2x::iop::RpcRequest request)
{
    auto scope = m_iopHost->enterCall(ctx, rdram);
    request.callToken = scope.token();
    return m_iopSubsystem->handleRpc(request);
}

void PS2Runtime::notifyIopSifTransfer(uint8_t *rdram, const ps2x::iop::SifTransfer &transfer)
{
    auto scope = m_iopHost->enterCall(nullptr, rdram);
    m_iopSubsystem->onSifTransfer(transfer);
}

void PS2Runtime::advanceIopEeCycles(uint64_t eeCycles) noexcept
{
    m_iopSubsystem->runEeCycles(eeCycles);
}

void PS2Runtime::resetIop()
{
    m_iopSubsystem->reset();
}

ps2x::iop::DebugSnapshot PS2Runtime::iopDebugSnapshot() const
{
    return m_iopSubsystem->debugSnapshot();
}

uint32_t PS2Runtime::allocateIopMemory(uint32_t size, uint32_t alignment)
{
    return m_iopSubsystem ? m_iopSubsystem->allocateMemory(size, alignment) : 0u;
}

bool PS2Runtime::freeIopMemory(uint32_t address)
{
    return m_iopSubsystem && m_iopSubsystem->freeMemory(address);
}

bool PS2Runtime::readIopMemory(uint32_t address, void *destination, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->readMemory(address, destination, size);
}

bool PS2Runtime::writeIopMemory(uint32_t address, const void *source, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->writeMemory(address, source, size);
}

bool PS2Runtime::zeroIopMemory(uint32_t address, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->zeroMemory(address, size);
}

bool PS2Runtime::isIopMemoryRange(uint32_t address, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->isMemoryRange(address, size);
}

bool PS2Runtime::syncCoreSubsystems()
{
    uint8_t *const rdram = m_memory.getRDRAM();
    uint8_t *const gsVram = m_memory.getGSVRAM();
    if (!rdram || !gsVram)
    {
        return false;
    }

    if (m_boundRdram == rdram && m_boundGSVram == gsVram)
    {
        return true;
    }

    ps2x_mtvuSync(8); // rebinding resets VU1/GS state the MTVU worker may still be using
    m_gs.init(gsVram, static_cast<uint32_t>(PS2_GS_VRAM_SIZE), &m_memory.gs());
    // claude-gsfront: on the MTVU worker, GIF packets go to the GS front thread
    // (PS2_MEMORY.cpp, PS2X_GSFRONT=0 turns it off); elsewhere they run here as before.
    ps2x_gsfrontSetPacketFn([](void *gs, const uint8_t *data, uint32_t size)
                            { static_cast<GS *>(gs)->processGIFPacket(data, size); },
                            &m_gs);
    m_gifArbiter.setProcessPacketFn([this](const uint8_t *data, uint32_t size)
                                    {
                                        if (!ps2x_gsfrontQueuePacket(data, size))
                                            m_gs.processGIFPacket(data, size);
                                    });
    m_memory.setGifArbiter(&m_gifArbiter);
    // VU1 runs from VIF1 MSCAL/MSCNT. With the MTVU worker (PS2X_MTVU) that happens on the
    // worker thread, which must not touch the EE scheduler's guest contexts: it uses the
    // FBRST value captured when the work was queued, and VPU_STAT's VU1 D/T stop bits are
    // only reported (ps2x_mtvuNoteVu1StopBits) instead of written into the EE context.
    m_memory.setVu1MscalCallback([this](uint32_t startPC, uint32_t top, uint32_t itop)
                                 {
                                     const bool onWorker = ps2x_mtvuOnWorkerThread();
                                     R5900Context *cpuContext = nullptr;
                                     if (!onWorker)
                                     {
                                         cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                         if (!cpuContext)
                                         {
                                             cpuContext = &m_cpuContext;
                                         }
                                     }
                                     const uint32_t fbrst = onWorker ? ps2x_mtvuJobVu0Fbrst() : cpuContext->vu0_fbrst;
                                     m_vu1.state().dBitEnabled =
                                         (fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled =
                                         (fbrst & (1u << 11)) != 0u;
                                     m_vu1.execute(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                   m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                   m_gs, &m_memory, startPC, top, itop, 65536);
                                     const uint32_t stopBits =
                                         (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                         (m_vu1.state().stoppedByT ? 0x0400u : 0u);
                                     if (cpuContext)
                                         cpuContext->vu0_vpu_stat = (cpuContext->vu0_vpu_stat & ~0x0600u) | stopBits;
                                     else
                                         ps2x_mtvuNoteVu1StopBits(stopBits); });
    m_memory.setVu1MscntCallback([this](uint32_t top, uint32_t itop)
                                 {
                                     const bool onWorker = ps2x_mtvuOnWorkerThread();
                                     R5900Context *cpuContext = nullptr;
                                     if (!onWorker)
                                     {
                                         cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                         if (!cpuContext)
                                         {
                                             cpuContext = &m_cpuContext;
                                         }
                                     }
                                     const uint32_t fbrst = onWorker ? ps2x_mtvuJobVu0Fbrst() : cpuContext->vu0_fbrst;
                                     m_vu1.state().dBitEnabled =
                                         (fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled =
                                         (fbrst & (1u << 11)) != 0u;
                                     m_vu1.resume(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                  m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                  m_gs, &m_memory, top, itop, 65536);
                                     const uint32_t stopBits =
                                         (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                         (m_vu1.state().stoppedByT ? 0x0400u : 0u);
                                     if (cpuContext)
                                         cpuContext->vu0_vpu_stat = (cpuContext->vu0_vpu_stat & ~0x0600u) | stopBits;
                                     else
                                         ps2x_mtvuNoteVu1StopBits(stopBits); });
    // FBRST as the EE sees it when MTVU work is queued (EE thread).
    ps2x_mtvuSetEeFbrstProvider([](void *user) -> uint32_t
                                {
                                    PS2Runtime *rt = static_cast<PS2Runtime *>(user);
                                    R5900Context *cpuContext = rt->m_eeScheduler ? rt->m_eeScheduler->currentContext() : nullptr;
                                    if (!cpuContext)
                                        cpuContext = &rt->m_cpuContext;
                                    return cpuContext->vu0_fbrst; },
                                this);
    resetIop();
    m_vu0.reset();
    m_vu1.reset();

    m_boundRdram = rdram;
    m_boundGSVram = gsVram;
    return true;
}

namespace
{
    // claude-release: switches for players, read once
    bool playerSwitch(const char *name, bool def)
    {
        const char *v = std::getenv(name);
        return v && *v ? v[0] != '0' : def;
    }
#if !defined(PLATFORM_VITA)
    void playerWindow()
    {
        const char *v = std::getenv("PS2X_WINDOW");
        const int monitor = GetCurrentMonitor(), mw = GetMonitorWidth(monitor), mh = GetMonitorHeight(monitor);
        if (v && *v && mw > 0 && mh > 0)
        {
            int height = std::atoi(v);
            if (height <= 0)
            {
                height = 480;
                for (const int one : {720, 960, 1200, 1440})
                    if (one * 100 <= mh * 85 && one * 4 / 3 * 100 <= mw * 85)
                        height = one;
            }
            height = std::clamp(height, 240, std::max(240, mh));
            SetWindowSize(height * 4 / 3, height);
            const Vector2 at = GetMonitorPosition(monitor);
            SetWindowPosition(static_cast<int>(at.x) + (mw - height * 4 / 3) / 2, static_cast<int>(at.y) + std::max(30, (mh - height) / 2));
        }
        if (playerSwitch("PS2X_FULLSCREEN", false))
            ToggleBorderlessWindowed();
    }
#endif
}

bool PS2Runtime::initialize(const char *title)
{
    try
    {
        if (!m_memory.initialize())
        {
            std::cerr << "Failed to initialize PS2 memory" << std::endl;
            return false;
        }

        if (!syncCoreSubsystems())
        {
            std::cerr << "Failed to bind runtime core subsystems" << std::endl;
            return false;
        }
#if defined(PLATFORM_VITA)
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title); // raylib vita does not support audio
#else
        SetConfigFlags(FLAG_WINDOW_RESIZABLE);
        (void)title;
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, "Shadow Hearts: Covenant");
        playerWindow(); // claude-release
        if (!(std::getenv("PS2X_ESC_QUIT") && std::getenv("PS2X_ESC_QUIT")[0] == '1'))
            SetExitKey(KEY_NULL); // claude-safety: Esc is Circle on the pad, it closed the game too
        InitAudioDevice();
        m_audioBackend.setAudioReady(IsAudioDeviceReady());
        if (IsAudioDeviceReady() && !(std::getenv("PS2X_SPU2") && std::getenv("PS2X_SPU2")[0] == '0'))
        {
            // Sound from the emulated SPU2 (IOP side), pulled by the audio thread.
            SetAudioStreamBufferSizeDefault(1024);
            static AudioStream spu2Stream = LoadAudioStream(48000, 16, 2);
            SetAudioStreamCallback(spu2Stream, [](void *buffer, unsigned int frames)
                                   { ps2x_spu2Mix(static_cast<int16_t *>(buffer), frames); });
            PlayAudioStream(spu2Stream);
        }
#endif
        SetTargetFPS(showOnNew() ? 0 : 60); // claude-show: 0 = the loop in run() waits, not EndDrawing
        if (m_debugUiInitCallback)
        {
            m_debugUiInitCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = true;
        }

        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Failed to initialize PS2 runtime: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "Failed to initialize PS2 runtime: unknown exception" << std::endl;
    }

    return false;
}

bool PS2Runtime::loadELF(const std::string &elfPath)
{
    configureIoPathsFromElf(elfPath);

    std::ifstream file(elfPath, std::ios::binary);
    if (!file)
    {
        std::cerr << "Failed to open ELF file: " << elfPath << std::endl;
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < static_cast<std::streamoff>(sizeof(ElfHeader)))
    {
        std::cerr << "ELF file is too small: " << elfPath << std::endl;
        return false;
    }
    file.seekg(0, std::ios::beg);

    ElfHeader header{};
    if (!file.read(reinterpret_cast<char *>(&header), sizeof(header)))
    {
        std::cerr << "Failed to read ELF header from: " << elfPath << std::endl;
        return false;
    }

    if (header.magic != ELF_MAGIC)
    {
        std::cerr << "Invalid ELF magic number" << std::endl;
        return false;
    }

    if (header.elf_class != 1u || header.endianness != 1u)
    {
        std::cerr << "Unsupported ELF format (expected 32-bit little-endian)." << std::endl;
        return false;
    }

    if (header.machine != EM_MIPS || header.type != ET_EXEC)
    {
        std::cerr << "Not a MIPS executable ELF file" << std::endl;
        return false;
    }

    if (header.phnum != 0u && header.phentsize < sizeof(ProgramHeader))
    {
        std::cerr << "Unsupported ELF program-header entry size: " << header.phentsize << std::endl;
        return false;
    }

    const uint64_t programHeaderTableEnd =
        static_cast<uint64_t>(header.phoff) +
        static_cast<uint64_t>(header.phnum) * static_cast<uint64_t>(header.phentsize);
    if (programHeaderTableEnd > static_cast<uint64_t>(fileSize))
    {
        std::cerr << "ELF program-header table is out of range." << std::endl;
        return false;
    }

    m_cpuContext.pc = header.entry;
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);

    uint32_t maxLoadedRdramEnd = kGuestHeapDefaultBase;
    uint32_t moduleBase = std::numeric_limits<uint32_t>::max();
    uint32_t moduleEnd = 0u;
    bool loadedAnySegment = false;

    for (uint16_t i = 0; i < header.phnum; i++)
    {
        const uint64_t phOffset =
            static_cast<uint64_t>(header.phoff) +
            static_cast<uint64_t>(i) * static_cast<uint64_t>(header.phentsize);
        if (phOffset + sizeof(ProgramHeader) > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF program header " << i << " is out of range." << std::endl;
            return false;
        }

        ProgramHeader ph{};
        file.seekg(static_cast<std::streamoff>(phOffset), std::ios::beg);
        if (!file.read(reinterpret_cast<char *>(&ph), sizeof(ph)))
        {
            std::cerr << "Failed to read ELF program header " << i << std::endl;
            return false;
        }

        if (ph.type != PT_LOAD || ph.memsz == 0u)
        {
            continue;
        }

        if (ph.filesz > ph.memsz)
        {
            std::cerr << "ELF segment " << i << " has filesz > memsz." << std::endl;
            return false;
        }

        const uint64_t segmentFileEnd = static_cast<uint64_t>(ph.offset) + static_cast<uint64_t>(ph.filesz);
        if (segmentFileEnd > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF segment " << i << " exceeds file bounds." << std::endl;
            return false;
        }

        const bool scratch =
            ph.vaddr >= PS2_SCRATCHPAD_BASE &&
            ph.vaddr < (PS2_SCRATCHPAD_BASE + PS2_SCRATCHPAD_SIZE);

        uint32_t physAddr = 0u;
        try
        {
            physAddr = m_memory.translateAddress(ph.vaddr);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Failed to translate ELF segment " << i
                      << " virtual address 0x" << std::hex << ph.vaddr
                      << std::dec << ": " << e.what() << std::endl;
            return false;
        }
        const uint64_t regionSize = scratch ? static_cast<uint64_t>(PS2_SCRATCHPAD_SIZE)
                                            : static_cast<uint64_t>(PS2_RAM_SIZE);
        const uint64_t segmentMemEnd = static_cast<uint64_t>(physAddr) + static_cast<uint64_t>(ph.memsz);
        if (segmentMemEnd > regionSize)
        {
            std::cerr << "ELF segment " << i << " exceeds "
                      << (scratch ? "scratchpad" : "RDRAM")
                      << " bounds (vaddr=0x" << std::hex << ph.vaddr
                      << " memsz=0x" << ph.memsz << std::dec << ")." << std::endl;
            return false;
        }

        uint8_t *destBase = scratch ? m_memory.getScratchpad() : m_memory.getRDRAM();
        if (!destBase)
        {
            std::cerr << "ELF segment " << i << " has no destination memory backing." << std::endl;
            return false;
        }

        uint8_t *dest = destBase + physAddr;
        if (ph.filesz > 0u)
        {
            file.seekg(static_cast<std::streamoff>(ph.offset), std::ios::beg);
            if (!file.read(reinterpret_cast<char *>(dest), ph.filesz))
            {
                std::cerr << "Failed to read ELF segment " << i << " payload." << std::endl;
                return false;
            }
        }

        if (ph.memsz > ph.filesz)
        {
            std::memset(dest + ph.filesz, 0, ph.memsz - ph.filesz);
        }

        RUNTIME_LOG("Loading segment: 0x" << std::hex << ph.vaddr
                                          << " - 0x" << (static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz))
                                          << " (filesz: 0x" << ph.filesz
                                          << ", memsz: 0x" << ph.memsz << ")"
                                          << std::dec << std::endl);

        if (!scratch)
        {
            maxLoadedRdramEnd = std::max(maxLoadedRdramEnd, static_cast<uint32_t>(segmentMemEnd));
        }

        if (ph.flags & 0x1u) // PF_X
        {
            const uint64_t execEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.filesz);
            if (execEnd <= std::numeric_limits<uint32_t>::max())
            {
                m_memory.registerCodeRegion(ph.vaddr, static_cast<uint32_t>(execEnd));
            }
        }

        loadedAnySegment = true;
        moduleBase = std::min(moduleBase, ph.vaddr);
        const uint64_t segmentVirtualEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz);
        const uint32_t clampedVirtualEnd =
            (segmentVirtualEnd > std::numeric_limits<uint32_t>::max())
                ? std::numeric_limits<uint32_t>::max()
                : static_cast<uint32_t>(segmentVirtualEnd);
        moduleEnd = std::max(moduleEnd, clampedVirtualEnd);
    }

    if (!loadedAnySegment)
    {
        std::cerr << "ELF contains no loadable PT_LOAD segments." << std::endl;
        return false;
    }

    if (maxLoadedRdramEnd > PS2_RAM_SIZE)
    {
        maxLoadedRdramEnd = PS2_RAM_SIZE;
    }

    const uint32_t paddedEnd = (maxLoadedRdramEnd > (PS2_RAM_SIZE - kGuestHeapSafetyPad))
                                   ? PS2_RAM_SIZE
                                   : (maxLoadedRdramEnd + kGuestHeapSafetyPad);
    const uint32_t suggestedHeapBase = alignGuestHeapValue(paddedEnd, kGuestHeapDefaultAlignment);
    {
        std::lock_guard<std::mutex> lock(m_guestHeapMutex);
        if (!m_guestHeapConfigured)
        {
            const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
            m_guestHeapSuggestedBase = std::min(suggestedHeapBase, hardLimit);
            m_guestHeapBase = m_guestHeapSuggestedBase;
            m_guestHeapEnd = m_guestHeapSuggestedBase;
            m_guestHeapLimit = hardLimit;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
        const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
        m_asyncCallbackStackFloor = std::min(std::max(hardLimit, suggestedHeapBase), PS2_RAM_SIZE);
        m_asyncCallbackStackTop = PS2_RAM_SIZE;
    }

    LoadedModule module;
    module.name = elfPath.substr(elfPath.find_last_of("/\\") + 1);
    module.baseAddress = (moduleBase == std::numeric_limits<uint32_t>::max()) ? 0x00100000u : moduleBase;
    module.size = (moduleEnd > module.baseAddress) ? static_cast<size_t>(moduleEnd - module.baseAddress) : 0u;
    module.active = true;

    m_loadedModules.push_back(module);

    uint32_t elfCrc32 = 0u;
    const bool elfCrc32Valid = computeFileCrc32(elfPath, elfCrc32);
    if (!elfCrc32Valid)
    {
        std::cerr << "[ps2xIOP] failed to compute ELF CRC32 for '" << elfPath << "'" << std::endl;
    }
    ps2x::iop::GameIdentity identity;
    identity.elfName = module.name;
    identity.entryPoint = m_cpuContext.pc;
    identity.crc32 = elfCrc32;
    std::string romError;
    if (!m_romDevice.configure(identity, &romError))
    {
        std::cerr << "[ROM0] failed to configure profile: " << romError << std::endl;
        return false;
    }

    m_iopSubsystem->reset();

    ps2_game_overrides::applyMatching(*this,
                                      elfPath,
                                      m_cpuContext.pc,
                                      elfCrc32,
                                      elfCrc32Valid);

    RUNTIME_LOG("ELF file loaded successfully. Entry point: 0x" << std::hex << m_cpuContext.pc << std::dec);
    return true;
}

const PS2Runtime::IoPaths &PS2Runtime::getIoPaths()
{
    return runtimeIoPaths();
}

void PS2Runtime::setIoPaths(const IoPaths &paths)
{
    IoPaths normalized = paths;
    normalized.elfPath = normalizeAbsolutePath(normalized.elfPath);
    normalized.elfDirectory = normalizeAbsolutePath(normalized.elfDirectory);
    normalized.hostRoot = normalizeAbsolutePath(normalized.hostRoot);
    normalized.cdRoot = normalizeAbsolutePath(normalized.cdRoot);
    normalized.mcRoot = normalizeAbsolutePath(normalized.mcRoot);
    normalized.cdImage = normalizeAbsolutePath(normalized.cdImage);

    if (normalized.elfDirectory.empty() && !normalized.elfPath.empty())
    {
        normalized.elfDirectory = normalized.elfPath.parent_path();
    }

    if (normalized.hostRoot.empty())
    {
        normalized.hostRoot = normalized.elfDirectory;
    }
    if (normalized.cdRoot.empty())
    {
        normalized.cdRoot = normalized.elfDirectory;
    }
    if (normalized.mcRoot.empty())
    {
        normalized.mcRoot = normalized.elfDirectory / "mc0";
    }

    runtimeIoPaths() = normalized;
}

void PS2Runtime::configureIoPathsFromElf(const std::string &elfPath)
{
    IoPaths paths = runtimeIoPaths();
    paths.elfPath = normalizeAbsolutePath(std::filesystem::path(elfPath));
    if (!paths.elfPath.empty())
    {
        paths.elfDirectory = paths.elfPath.parent_path();
    }

    if (!paths.elfDirectory.empty())
    {
        paths.hostRoot = paths.elfDirectory;
        paths.cdRoot = paths.elfDirectory;
        paths.mcRoot = paths.elfDirectory / "mc0";
    }

    if (const char* card = std::getenv("PS2X_VULKAN_MC_ROOT"); card && *card)
    {
        const auto target = normalizeAbsolutePath(std::filesystem::path(card));
        if (target == normalizeAbsolutePath(paths.elfDirectory / "mc0") ||
            !std::filesystem::is_directory(target))
            throw std::runtime_error("PS2X_VULKAN_MC_ROOT must select the separate test card");
        paths.mcRoot = target;
        std::cout << "[io] Test memory card: " << paths.mcRoot.string() << std::endl;
    }
    else if (const char* mode = std::getenv("PS2X_GS_VULKAN"); mode && *mode)
        throw std::runtime_error("Set PS2X_VULKAN_MC_ROOT to the separate test card");

    // Optional disc image for raw sector reads (sceCdRead by LBN). Games that walk the
    // ISO9660 filesystem themselves need this; the extracted folder alone is not enough.
    if (const char *image = std::getenv("PS2X_CD_IMAGE"); image && *image)
    {
        paths.cdImage = normalizeAbsolutePath(std::filesystem::path(image));
        std::cout << "[io] CD image: " << paths.cdImage.string() << std::endl;
    }

    setIoPaths(paths);
}

namespace
{
    bool generatedFunctionTableSlot(uint32_t address, uint32_t &slot)
    {
        if ((address & 3u) != 0u || g_ps2RecompiledFunctionTableSlotCount == 0u)
        {
            return false;
        }

        if (address < g_ps2RecompiledFunctionTableBase || address >= g_ps2RecompiledFunctionTableEnd)
        {
            return false;
        }

        const uint32_t offset = address - g_ps2RecompiledFunctionTableBase;
        slot = offset >> 2;
        return slot < g_ps2RecompiledFunctionTableSlotCount;
    }
}

bool PS2Runtime::replaceFunction(uint32_t address, RecompiledFunction func)
{
    uint32_t slot = 0u;
    if (!generatedFunctionTableSlot(address, slot))
    {
        std::cerr << "[function-table] cannot replace guest PC 0x" << std::hex << address
                  << ": outside generated dense table [0x" << g_ps2RecompiledFunctionTableBase
                  << ", 0x" << g_ps2RecompiledFunctionTableEnd << ")"
                  << std::dec << std::endl;
        return false;
    }

    g_ps2RecompiledFunctionTable[slot] = func;
    return true;
}

bool PS2Runtime::registerFunction(uint32_t address, RecompiledFunction func)
{
    return replaceFunction(address, func);
}

namespace ps2x_overlay
{
    namespace
    {
        std::vector<Bank> &banks()
        {
            static std::vector<Bank> list;
            return list;
        }

        const Bank *loadedBank(const uint8_t *rdram, uint32_t address)
        {
            if (!rdram || (address & 3u) != 0u)
            {
                return nullptr;
            }
            for (const Bank &bank : banks())
            {
                if (address < bank.tableBase || ((address - bank.tableBase) >> 2) >= bank.slotCount)
                {
                    continue;
                }
                if (bank.signatureAddr == 0u)
                {
                    // Always-active supplement bank (e.g. extra entry points into the main executable).
                    if (bank.table[(address - bank.tableBase) >> 2] != nullptr)
                    {
                        return &bank;
                    }
                    continue;
                }
                const uint32_t sig = bank.signatureAddr & 0x1FFFFFFu;
                if (sig + 8u > PS2_RAM_SIZE)
                {
                    continue;
                }
                uint32_t w0 = 0, w1 = 0;
                std::memcpy(&w0, rdram + sig, 4);
                std::memcpy(&w1, rdram + sig + 4, 4);
                if (w0 == bank.signature0 && w1 == bank.signature1)
                {
                    return &bank;
                }
            }
            return nullptr;
        }
    }

    void registerBank(const Bank &bank)
    {
        banks().push_back(bank);
    }

    // claude-hotgen: one entry of a bank's table, if it still holds `before`. The tables are the generated files' g_table arrays.
    bool exchange(const char *name, uint32_t address, PS2Runtime::RecompiledFunction before, PS2Runtime::RecompiledFunction after)
    {
        for (const Bank &bank : banks())
        {
            if (std::strcmp(bank.name, name) != 0 || address < bank.tableBase || ((address - bank.tableBase) >> 2) >= bank.slotCount)
                continue;
            PS2Runtime::RecompiledFunction &slot = const_cast<PS2Runtime::RecompiledFunction &>(bank.table[(address - bank.tableBase) >> 2]);
            if (slot != before)
                continue;
            slot = after;
            return true;
        }
        return false;
    }

    PS2Runtime::RecompiledFunction find(const uint8_t *rdram, uint32_t address)
    {
        const Bank *bank = loadedBank(rdram, address);
        return bank ? bank->table[(address - bank->tableBase) >> 2] : nullptr;
    }

    const char *loadedBankName(const uint8_t *rdram, uint32_t address)
    {
        const Bank *bank = loadedBank(rdram, address);
        return bank ? bank->name : nullptr;
    }

    void buildTable(PS2Runtime::RecompiledFunction *table, uint32_t slotCount,
                    const PS2Runtime::RecompiledFunction *functions,
                    const Run *runs, uint32_t runCount)
    {
        for (uint32_t i = 0; i < runCount; ++i)
        {
            const Run &run = runs[i];
            for (uint32_t k = 0; k < run.count && run.firstSlot + k < slotCount; ++k)
            {
                table[run.firstSlot + k] = functions[run.functionIndex];
            }
        }
    }
}

// claude-onelookup: see patch_onelookup.py.
static int oneLookupModeInit()
{
    const char *v = std::getenv("PS2X_DISPATCH_ONE_LOOKUP");
    const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
    std::fprintf(stderr, "[onelookup] guest calls look their target up %s (PS2X_DISPATCH_ONE_LOOKUP=%d)\n",
                 m == 0 ? "twice" : (m == 2 ? "both ways, compared" : "once"), m);
    return m;
}
static const int g_oneLookupMode = oneLookupModeInit();
static uint64_t g_oneLookupChecked = 0, g_oneLookupBad = 0;

bool PS2Runtime::hasFunction(uint32_t address) const
{
    uint32_t slot = 0u;
    if (generatedFunctionTableSlot(address, slot) && g_ps2RecompiledFunctionTable[slot] != nullptr)
    {
        return true;
    }
    return ps2x_overlay::find(const_cast<PS2Memory &>(m_memory).getRDRAM(), address) != nullptr;
}

const char *describeGuestBranchKind(PS2Runtime::GuestBranchKind kind)
{
    switch (kind)
    {
    case PS2Runtime::GuestBranchKind::DirectJump:
        return "DirectJump";
    case PS2Runtime::GuestBranchKind::DirectCall:
        return "DirectCall";
    case PS2Runtime::GuestBranchKind::IndirectJump:
        return "IndirectJump";
    case PS2Runtime::GuestBranchKind::IndirectCall:
        return "IndirectCall";
    case PS2Runtime::GuestBranchKind::Return:
        return "Return";
    default:
        return "Unknown";
    }
}

PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t address)
{
    pushDispatchPc(address);

    uint32_t slot = 0u;
    if (generatedFunctionTableSlot(address, slot))
    {
        RecompiledFunction fn = g_ps2RecompiledFunctionTable[slot];
        if (fn != nullptr)
        {
            return fn;
        }
    }
    if (RecompiledFunction fn = ps2x_overlay::find(m_memory.getRDRAM(), address))
    {
        return fn;
    }

    std::cerr << "Error: No exact recompiled function for guest PC 0x" << std::hex << address
              << " tableBase=0x" << g_ps2RecompiledFunctionTableBase
              << " tableEnd=0x" << g_ps2RecompiledFunctionTableEnd
              << " codeRegion=" << (m_memory.isCodeAddress(address) ? "yes" : "no")
              << " trace=" << formatDispatchHistory()
              << std::dec << std::endl;

    static RecompiledFunction missingFunction = [](uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t badPc = ctx->pc;
        runtime->reportMissingFunction(rdram,
                                       ctx,
                                       badPc,
                                       0u,
                                       PS2Runtime::GuestBranchKind::IndirectJump,
                                       "dispatch");
    };

    return missingFunction;
}

void PS2Runtime::setMissingFunctionPolicy(MissingFunctionPolicy policy)
{
    m_missingFunctionPolicy.store(static_cast<uint32_t>(policy), std::memory_order_release);
}

PS2Runtime::MissingFunctionPolicy PS2Runtime::missingFunctionPolicy() const
{
    return static_cast<MissingFunctionPolicy>(m_missingFunctionPolicy.load(std::memory_order_acquire));
}

void PS2Runtime::resetMissingFunctionReportOnce()
{
    m_missingFunctionReported.store(false, std::memory_order_release);
}

void PS2Runtime::reportMissingFunction(uint8_t *rdram,
                                       R5900Context *ctx,
                                       uint32_t targetPc,
                                       uint32_t sourcePc,
                                       GuestBranchKind kind,
                                       const char *debugName)
{
    const MissingFunctionPolicy policy = missingFunctionPolicy();
    const bool firstReport = !m_missingFunctionReported.exchange(true, std::memory_order_acq_rel);

    const uint32_t pc = ctx->pc;
    const uint32_t ra = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[31], 0));
    const uint32_t sp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[29], 0));
    const uint32_t gp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[28], 0));
    const uint32_t a0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[4], 0));
    const uint32_t a1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[5], 0));
    const uint32_t a2 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[6], 0));
    const uint32_t a3 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[7], 0));
    const uint32_t s0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[16], 0));
    const uint32_t s1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[17], 0));
    const uint32_t v0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[2], 0));
    const uint32_t v1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[3], 0));

    auto readGuestU32At = [rdram](uint32_t addr, uint32_t &out) -> bool
    {
        // TODO this !rdram exist only because of test fix those test later
        if (!rdram || addr > PS2_RAM_SIZE - sizeof(uint32_t))
        {
            out = 0u;
            return false;
        }

        std::memcpy(&out, rdram + addr, sizeof(uint32_t));
        return true;
    };

    auto readGuestU32Offset = [&readGuestU32At](uint32_t base, uint32_t offset, uint32_t &out) -> bool
    {
        if (base > PS2_RAM_SIZE - sizeof(uint32_t) || offset > PS2_RAM_SIZE - sizeof(uint32_t) - base)
        {
            out = 0u;
            return false;
        }

        return readGuestU32At(base + offset, out);
    };

    uint32_t a0Word0 = 0u;
    uint32_t a0Word4 = 0u;
    uint32_t a0Word8 = 0u;
    uint32_t a0WordC = 0u;
    const bool a0Readable =
        readGuestU32Offset(a0, 0x00u, a0Word0) &&
        readGuestU32Offset(a0, 0x04u, a0Word4) &&
        readGuestU32Offset(a0, 0x08u, a0Word8) &&
        readGuestU32Offset(a0, 0x0cu, a0WordC);

    uint32_t s0Word0 = 0u;
    uint32_t s0Word4 = 0u;
    uint32_t s0Word8 = 0u;
    uint32_t s0WordC = 0u;
    const bool s0Readable =
        readGuestU32Offset(s0, 0x00u, s0Word0) &&
        readGuestU32Offset(s0, 0x04u, s0Word4) &&
        readGuestU32Offset(s0, 0x08u, s0Word8) &&
        readGuestU32Offset(s0, 0x0cu, s0WordC);

    uint32_t recordWord0 = 0u;
    uint32_t recordWord4 = 0u;
    uint32_t recordWord8 = 0u;
    uint32_t recordWordC = 0u;
    const bool recordReadable =
        s0Readable && s0Word4 != 0u &&
        readGuestU32Offset(s0Word4, 0x00u, recordWord0) &&
        readGuestU32Offset(s0Word4, 0x04u, recordWord4) &&
        readGuestU32Offset(s0Word4, 0x08u, recordWord8) &&
        readGuestU32Offset(s0Word4, 0x0cu, recordWordC);

    uint32_t vtableSlot0 = 0u;
    uint32_t vtableSlot4 = 0u;
    uint32_t vtableSlot8 = 0u;
    uint32_t vtableSlotC = 0u;
    const bool vtableReadable =
        a0Readable && a0Word0 != 0u &&
        readGuestU32Offset(a0Word0, 0x00u, vtableSlot0) &&
        readGuestU32Offset(a0Word0, 0x04u, vtableSlot4) &&
        readGuestU32Offset(a0Word0, 0x08u, vtableSlot8) &&
        readGuestU32Offset(a0Word0, 0x0cu, vtableSlotC);

    if (sourcePc == 0x409248u && targetPc == 0u)
        saveBattleCallbackCapture(rdram, *ctx);

    if (firstReport)
    {
        std::ostringstream oss;
        oss << "[guest-branch:missing-target] kind=" << describeGuestBranchKind(kind)
            << " op=" << (debugName ? debugName : "<unknown>")
            << " source=0x" << std::hex << sourcePc
            << " target=0x" << targetPc
            << " pc=0x" << pc
            << " ra=0x" << ra
            << " sp=0x" << sp
            << " gp=0x" << gp
            << " a0=0x" << a0
            << " a1=0x" << a1
            << " a2=0x" << a2
            << " a3=0x" << a3
            << " s0=0x" << s0
            << " s1=0x" << s1
            << " v0=0x" << v0
            << " v1=0x" << v1
            << " a0Readable=" << (a0Readable ? "yes" : "no")
            << " a0[0]=0x" << a0Word0
            << " a0[4]=0x" << a0Word4
            << " a0[8]=0x" << a0Word8
            << " a0[c]=0x" << a0WordC
            << " s0Readable=" << (s0Readable ? "yes" : "no")
            << " s0[0]=0x" << s0Word0
            << " s0[4]=0x" << s0Word4
            << " s0[8]=0x" << s0Word8
            << " s0[c]=0x" << s0WordC
            << " recordReadable=" << (recordReadable ? "yes" : "no")
            << " record[0]=0x" << recordWord0
            << " record[4]=0x" << recordWord4
            << " record[8]=0x" << recordWord8
            << " record[c]=0x" << recordWordC
            << " vtableReadable=" << (vtableReadable ? "yes" : "no")
            << " vtbl[0]=0x" << vtableSlot0
            << " vtbl[4]=0x" << vtableSlot4
            << " vtbl[8]=0x" << vtableSlot8
            << " vtbl[c]=0x" << vtableSlotC
            << " codeRegion=" << (m_memory.isCodeAddress(targetPc) ? "yes" : "no")
            << " policy=" << static_cast<uint32_t>(policy)
            << " trace=" << formatDispatchHistory()
            << std::dec;

        static std::mutex s_missingFunctionLogMutex;
        {
            std::lock_guard<std::mutex> lock(s_missingFunctionLogMutex);
            std::cerr << oss.str() << std::endl;
        }
    }

    if (firstReport && policy == MissingFunctionPolicy::BreakOnce)
    {
#if defined(_MSC_VER)
        __debugbreak();
#endif // TODO others breakpoints
    }

    if (ctx)
    {
        ctx->pc = targetPc;
    }

    if (policy == MissingFunctionPolicy::Stop)
    {
        requestStop();
    }
}

// Guest RAM for diagnostics outside the runtime (trace_hook.cpp's ring probe).
uint8_t *g_shcRdram = nullptr;

#include "live_probe.h"

// ---- exitloop diagnostics (PS2X_ZONE_LOG=1): field trigger zones and event requests ----
namespace
{
bool zoneLogOn()
{
    static const bool on = [] { const char *v = std::getenv("PS2X_ZONE_LOG"); return v && *v && *v != '0'; }();
    return on;
}
uint8_t *zram(uint8_t *rdram, uint32_t a) { return rdram + (a & 0x1FFFFFFu); }
uint32_t zr32(uint8_t *rdram, uint32_t a) { uint32_t v; std::memcpy(&v, zram(rdram, a), 4); return v; }
float zrf(uint8_t *rdram, uint32_t a) { float v; std::memcpy(&v, zram(rdram, a), 4); return v; }
void zoneDump(uint8_t *rdram, uint32_t addr, uint32_t len, const char *tag)
{
    for (uint32_t o = 0; o < len; o += 16)
    {
        std::fprintf(stderr, "[zone-dump] %s %08x+%03x:", tag, addr, o);
        for (uint32_t k = 0; k < 16; k += 4)
            std::fprintf(stderr, " %08x", zr32(rdram, addr + o + k));
        std::fprintf(stderr, " | %g %g %g %g\n", zrf(rdram, addr + o), zrf(rdram, addr + o + 4),
                     zrf(rdram, addr + o + 8), zrf(rdram, addr + o + 12));
    }
}
struct ZoneCall { uint32_t zone, pos; };
uint32_t g_lastScriptOp = 0;
uint32_t g_walkFrame = 0x80000000u;
ZoneCall g_zoneCall{};
uint32_t g_zoneLastResult[64];
uint32_t g_zoneSeen[64];
uint32_t g_zoneSeenCount = 0;
int zoneSlot(uint32_t zone, bool &fresh)
{
    for (uint32_t i = 0; i < g_zoneSeenCount; ++i)
        if (g_zoneSeen[i] == zone) { fresh = false; return int(i); }
    fresh = true;
    if (g_zoneSeenCount < 64) { g_zoneSeen[g_zoneSeenCount] = zone; g_zoneLastResult[g_zoneSeenCount] = 0xDEADu; return int(g_zoneSeenCount++); }
    return -1;
}

void zoneBefore(uint8_t *rdram, const R5900Context &ctx, uint32_t target, uint32_t source)
{
    const uint32_t a0 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[4]));
    const uint32_t a1 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[5]));
    const uint32_t a2 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[6]));
    const uint32_t a3 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[7]));
    if (target == 0x4fda20u)
    {
        static uint32_t lastFrame = ~0u;
        if (g_ps2xFrameNo / 30u == lastFrame) return;
        lastFrame = g_ps2xFrameNo / 30u;
        const uint8_t busy = *zram(rdram, a0 + 0x189);
        const uint8_t n = *zram(rdram, a0 + 0x18a);
        std::fprintf(stderr, "[zone-scan] f=%u obj=%08x busy=%u n=%u\n", g_ps2xFrameNo, a0, busy, n);
        for (uint32_t i = 0; i < n && i < 32; ++i)
        {
            const uint32_t z = zr32(rdram, a0 + 0x1b8 + 4 * i);
            if (!z) continue;
            const uint8_t ce = *zram(rdram, z + 0xce);
            std::fprintf(stderr, "[zone-scan]   i=%u z=%08x flag90=%02x ce=%u ch=%08x cf=%u d0=%u ev=%08x\n", i, z,
                         *zram(rdram, z + 0x90), ce, ce ? zr32(rdram, a0 + 0x1b4 + 4u * ce) : 0u,
                         *zram(rdram, z + 0xcf), *zram(rdram, z + 0xd0), zr32(rdram, z + 0xf0));
        }
    }
    else if (target == 0x506c90u && source == 0x4f4684u)
    {
        // Region lookup: a0 = region set (field+0x1A8), a1 = position vector. Log when the
        // current region (field+0x8F8) is -1 (just after a map load) and every 30 flips.
        const uint32_t s4 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[20]));
        const int32_t cur = static_cast<int32_t>(zr32(rdram, s4 + 0x8f8));
        static uint32_t lastFrame = ~0u;
        static uint32_t dumpedSet = 0;
        if (cur != -1 && g_ps2xFrameNo / 30u == lastFrame) return;
        lastFrame = g_ps2xFrameNo / 30u;
        std::fprintf(stderr, "[region-pos] f=%u cur=%d set=%08x pos=(%.4f %.4f %.4f %.4f) a2=%08x a3=%08x\n",
                     g_ps2xFrameNo, cur, a0, zrf(rdram, a1), zrf(rdram, a1 + 4), zrf(rdram, a1 + 8),
                     zrf(rdram, a1 + 12), a2, a3);
        if (cur == -1 && a0 && dumpedSet != a0)
        {
            dumpedSet = a0;
            zoneDump(rdram, a0, 0x40, "rset");
            const uint32_t list = zr32(rdram, a0 + 8);
            if (list) zoneDump(rdram, list, 0x300, "rlist");
        }
    }
    else if (target == 0x50b240u)
    {
        g_walkFrame = g_ps2xFrameNo;
        std::fprintf(stderr, "[walk] f=%u from=%08x obj=%08x a1=%08x a2=%08x a3=%08x f12=%g pos=(%.3f %.3f %.3f) b118=%02x\n",
                     g_ps2xFrameNo, source, a0, a1, a2, a3, ctx.f[12], zrf(rdram, a0 + 0x10), zrf(rdram, a0 + 0x14),
                     zrf(rdram, a0 + 0x18), *zram(rdram, a0 + 0x118));
    }
    else if (target == 0x50d370u && source == 0x4f40b4u)
    {
        // Per-frame player position refresh in the field update (a1 = player object).
        if (g_ps2xFrameNo - g_walkFrame > 90u) return;
        static uint32_t lastFrame = ~0u;
        if (g_ps2xFrameNo == lastFrame) return;
        lastFrame = g_ps2xFrameNo;
        const uint32_t s4 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[20]));
        std::fprintf(stderr, "[player] f=%u obj=%08x pos=(%.3f %.3f %.3f) b118=%02x f17a=%02x f2130=(%.3f %.3f)\n",
                     g_ps2xFrameNo, a1, zrf(rdram, a1 + 0x10), zrf(rdram, a1 + 0x14), zrf(rdram, a1 + 0x18),
                     *zram(rdram, a1 + 0x118), *zram(rdram, s4 + 0x17a), zrf(rdram, s4 + 0x2130), zrf(rdram, s4 + 0x2138));
    }
    else if (target == 0x510d40u)
    {
        g_zoneCall = {a0, a1};
        bool fresh;
        zoneSlot(a0, fresh);
        if (fresh)
        {
            std::fprintf(stderr, "[zone-new] f=%u zone=%08x from=%08x cf=%u mesh=%08x\n", g_ps2xFrameNo, a0, source, a2, a3);
            zoneDump(rdram, a0, 0x100, "zone");
        }
    }
    else if (target == 0x4f7fb0u)
    {
        // FIELD script command: a1 = opcode, a3 = argument words.
        g_lastScriptOp = a1;
        std::fprintf(stderr, "[script-cmd] f=%u from=%08x op=%02x a2=%08x args=%08x %08x %08x %08x\n", g_ps2xFrameNo,
                     source, a1, a2, a3 ? zr32(rdram, a3) : 0u, a3 ? zr32(rdram, a3 + 4) : 0u,
                     a3 ? zr32(rdram, a3 + 8) : 0u, a3 ? zr32(rdram, a3 + 12) : 0u);
    }
    else if (target == 0x4fc710u || target == 0x4fc630u || target == 0x233da0u)
    {
        std::fprintf(stderr, "[map-change] f=%u %08x from=%08x a0=%08x a1=%08x a2=%08x\n", g_ps2xFrameNo, target,
                     source, a0, a1, a2);
    }
    else if (target == 0x4fc970u)
    {
        const uint32_t t0 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[8]));
        const uint32_t t1 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[9]));
        std::fprintf(stderr, "[zone-event] f=%u from=%08x obj=%08x kind=%u ev=%08x a3=%08x t0=%08x t1=%08x\n",
                     g_ps2xFrameNo, source, a0, a1, a2, a3, t0, t1);
    }
}

void zoneAfter(uint8_t *rdram, const R5900Context &ctx, uint32_t target, uint32_t source)
{
    const int32_t rv = static_cast<int32_t>(_mm_cvtsi128_si32(ctx.r[2]));
    if (target == 0x506c90u && source == 0x4f4684u)
    {
        // Region lookup in the field update (4F3150): s4 = field object, 0x2130 = player position,
        // 0x8F8 = current region, 0x178 = region event mask (bits 2..4).
        const uint32_t s4 = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[20]));
        const int32_t old = static_cast<int32_t>(zr32(rdram, s4 + 0x8f8));
        static uint32_t lastFrame = ~0u;
        if (rv == old && g_ps2xFrameNo / 30u == lastFrame) return;
        lastFrame = g_ps2xFrameNo / 30u;
        std::fprintf(stderr, "[region] f=%u obj=%08x new=%d old=%d fc=%08x m178=%02x pos=(%g %g %g) 8fc=%08x 900=%08x\n",
                     g_ps2xFrameNo, s4, rv, old, zr32(rdram, s4 + 0x1a8), *zram(rdram, s4 + 0x178),
                     zrf(rdram, s4 + 0x2130), zrf(rdram, s4 + 0x2134), zrf(rdram, s4 + 0x2138),
                     zr32(rdram, s4 + 0x8fc), zr32(rdram, s4 + 0x900));
        return;
    }
    if (target == 0x507620u && (source == 0x4f46a4u || source == 0x4f46c0u))
    {
        static uint32_t lastFrame = ~0u;
        static int32_t lastRv = 0x7fffffff;
        if (rv == lastRv && g_ps2xFrameNo / 30u == lastFrame) return;
        lastFrame = g_ps2xFrameNo / 30u; lastRv = rv;
        std::fprintf(stderr, "[region-id] f=%u from=%08x id=%d\n", g_ps2xFrameNo, source, rv);
        return;
    }
    if (target == 0x507660u && (source == 0x4f46e8u || source == 0x4f4740u))
    {
        const uint32_t p = static_cast<uint32_t>(rv);
        std::fprintf(stderr, "[region-info] f=%u from=%08x info=%08x b8=%02x\n", g_ps2xFrameNo, source, p,
                     p ? *zram(rdram, p + 8) : 0u);
        if (p) zoneDump(rdram, p, 0x20, "region");
        return;
    }
    if (target == 0x29b010u)
    {
        static int32_t last = 0x7fffffff;
        if (rv == last) return;
        last = rv;
        std::fprintf(stderr, "[map-id] f=%u from=%08x id=%08x\n", g_ps2xFrameNo, source, static_cast<uint32_t>(rv));
        return;
    }
    if (target == 0x4f7fb0u)
    {
        static uint32_t lastOp = ~0u; static int32_t lastRv = 0;
        if (g_lastScriptOp == lastOp && rv == lastRv) return;
        lastOp = g_lastScriptOp; lastRv = rv;
        std::fprintf(stderr, "[script-ret] f=%u op=%02x v0=%d\n", g_ps2xFrameNo, g_lastScriptOp, rv);
        return;
    }
    if (target == 0x4fca70u || target == 0x4fcbb0u)
    {
        std::fprintf(stderr, "[zone-event-path] f=%u %08x v0=%d\n", g_ps2xFrameNo, target, rv);
        return;
    }
    if (target != 0x510d40u) return;
    const int32_t v0 = static_cast<int32_t>(_mm_cvtsi128_si32(ctx.r[2]));
    bool fresh;
    const int slot = zoneSlot(g_zoneCall.zone, fresh);
    const uint32_t res = v0 >= 0 ? 1u : 0u;
    if (slot >= 0 && g_zoneLastResult[slot] == res && res == 0u)
    {
        static uint32_t lastFrame = ~0u;
        if (g_ps2xFrameNo / 60u == lastFrame) return;
        lastFrame = g_ps2xFrameNo / 60u;
    }
    if (slot >= 0) g_zoneLastResult[slot] = res;
    const uint32_t p = g_zoneCall.pos;
    std::fprintf(stderr, "[zone-test] f=%u zone=%08x v0=%d pos=(%g %g %g %g)\n", g_ps2xFrameNo, g_zoneCall.zone, v0,
                 zrf(rdram, p), zrf(rdram, p + 4), zrf(rdram, p + 8), zrf(rdram, p + 12));
}

// ---- Graveyard return fix (PS2X_GY_RETURN_FIX=0 disables) ----
// The Graveyard map (GY_00_D) leaves through "change map to previous" (script op20 with map 1), which
// reads the previous-map slot of the GS game-state record (+0x20 name, +0x66 entry, +0x68 position).
// Only 3F4F20 (run when the Graveyard is entered through the menu object) fills that slot. When a story
// script enters the Graveyard with a plain op20("GY_00_D") the slot stays empty, 3F7C40 falls back to the
// current map and the Graveyard reloads itself forever. Here, when a named map change to GY_00_D has just
// recorded the map being left (3F8280 called from 4FC630 at 4FC674), copy it into the previous slot the
// same way 3F4F20 does.
bool gyReturnFixOn()
{
    static const bool on = [] { const char *v = std::getenv("PS2X_GY_RETURN_FIX"); return !(v && *v == '0'); }();
    return on;
}
uint32_t g_gsRecord = 0;
void gyReturnFixAfterRecord(uint8_t *rdram, const R5900Context &ctx)
{
    const uint32_t name = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx.r[16])); // s0 of 4FC630 = requested map
    if (!g_gsRecord || name < 0x100000u || name >= 0x2000000u)
        return;
    if (std::memcmp(zram(rdram, name), "GY_00_D", 8) != 0)
        return;
    uint8_t *rec = zram(rdram, g_gsRecord);
    const char *cur = reinterpret_cast<const char *>(rec + 0x10);
    if (cur[0] == 0 || std::strncmp(cur, "GY_", 3) == 0)
        return; // nothing sensible to return to (or already inside the Graveyard)
    std::memcpy(rec + 0x20, rec + 0x10, 0x10); // previous map name
    std::memcpy(rec + 0x66, rec + 0x46, 2);    // previous entry
    std::memcpy(rec + 0x68, rec + 0x48, 8);    // previous position (saved by 3F8280)
    std::fprintf(stderr, "[gy-return] f=%u record=%08x previous map set to \"%.16s\"\n", g_ps2xFrameNo, g_gsRecord,
                 reinterpret_cast<const char *>(rec + 0x20));
}
} // namespace

#define TU_NAME "runtime:"
// claude-hotstatic: see patch_hot.py. hotCache<Read>() = Read(), kept after the first call.
namespace
{
const bool g_hotStaticsOn = []
{
    const char *v = std::getenv("PS2X_HOT_STATICS");
    const bool on = !(v && v[0] == '0');
    std::fprintf(stderr, "[hotstatic] %s switches read once and kept (PS2X_HOT_STATICS=%d)%s\n", TU_NAME,
                 on ? 1 : 0, on ? "" : ": every call reads them as before");
    return on;
}();
template <typename T, T (*Read)()>
struct HotCacheSlot
{
    static inline T value{};
    static inline std::atomic<bool> ready{false};
};
template <typename T, T (*Read)()>
inline T hotCache()
{
    using Slot = HotCacheSlot<T, Read>;
    if (Slot::ready.load(std::memory_order_acquire))
        return Slot::value;
    const T v = Read();
    if (g_hotStaticsOn)
    {
        Slot::value = v;
        Slot::ready.store(true, std::memory_order_release);
    }
    return v;
}
} // namespace
#undef TU_NAME
bool hotZoneLogRead() { return zoneLogOn(); }
bool hotBattleExitRead() { return battleExitCapturePath() != nullptr; }
bool hotReplayRead() { return gargoyleReplayPath() || fusionReplayPath(); }
bool hotGyReturnFixRead() { return gyReturnFixOn(); }
bool hotProbeFileRead() { return live_probe::filePath() != nullptr; }

// claude-gamefast: calls that need more than "look it up and run it" (see dispatchGuestBranchSlow), by low address bits.
// A clash only sends an ordinary call the long way.
namespace
{
int g_dispatchFast = -1; // -1 = not set up, 0 = off, 1 = on
bool g_dispatchProbe = false;
uint8_t g_dispatchSpecial[4096]; // 1 = as the caller, 2 = as the target
__declspec(noinline) void dispatchFastSetup()
{
    const char *v = std::getenv("PS2X_FAST_DISPATCH");
    const bool wanted = !(v && v[0] == '0');
    g_dispatchProbe = hotCache<bool, hotProbeFileRead>();
    const bool ok = wanted && g_hotStaticsOn && g_oneLookupMode == 1 && !hotCache<bool, hotZoneLogRead>() &&
                    !hotCache<bool, hotBattleExitRead>() && !hotCache<bool, hotReplayRead>();
    for (const uint32_t pc : {0x409248u, 0x4092bcu, 0x6b1fecu, 0x6cc888u, 0x40a21cu, 0x3f829cu, 0x4fc674u})
        g_dispatchSpecial[(pc >> 2) & 4095u] |= 1u;
    g_dispatchSpecial[(0x6a83d0u >> 2) & 4095u] |= 2u;
    g_dispatchFast = ok ? 1 : 0;
    std::fprintf(stderr, "[dispatch] short path for ordinary guest calls: %s (PS2X_FAST_DISPATCH)\n", ok ? "on" : "off");
}
} // namespace

bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram, R5900Context *ctx, uint32_t targetPc, uint32_t sourcePc, uint32_t fallthroughPc,
                                     GuestBranchKind kind, const char *debugName)
{
    if (g_dispatchFast <= 0 || rdram == nullptr || m_eeScheduler == nullptr ||
        ((g_dispatchSpecial[(sourcePc >> 2) & 4095u] & 1u) | (g_dispatchSpecial[(targetPc >> 2) & 4095u] & 2u)) != 0u)
        return dispatchGuestBranchSlow(rdram, ctx, targetPc, sourcePc, fallthroughPc, kind, debugName);
    if (g_dispatchProbe)
    {
        const uint32_t calls = live_probe::g_tickCalls + 1u;
        if (g_ps2xFrameNo != live_probe::g_lastCheckFrame || (calls & 0xFFFu) == 0u || live_probe::g_hasCallRules)
            return dispatchGuestBranchSlow(rdram, ctx, targetPc, sourcePc, fallthroughPc, kind, debugName);
        live_probe::g_tickCalls = calls;
    }
    g_shcRdram = rdram;
    ctx->pc = targetPc;
    if (m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))
    {
        ++g_eeSuspendCount;
        return false;
    }
    if (kind != GuestBranchKind::DirectCall && kind != GuestBranchKind::IndirectCall)
    {
        if (!hasFunction(targetPc))
            reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);
        ctx->pc = targetPc;
        return false;
    }
    uint32_t slot = 0u;
    RecompiledFunction fn = generatedFunctionTableSlot(targetPc, slot) ? g_ps2RecompiledFunctionTable[slot] : nullptr;
    if (fn == nullptr)
        fn = ps2x_overlay::find(m_memory.getRDRAM(), targetPc);
    if (fn == nullptr)
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);
        if (missingFunctionPolicy() == MissingFunctionPolicy::SkipCallDebug)
        {
            ctx->pc = fallthroughPc;
            return true;
        }
        if (missingFunctionPolicy() == MissingFunctionPolicy::ContinueToTarget)
            ctx->pc = targetPc;
        return false;
    }
    {
        DispatchHistory &h = g_dispatchHistory; // pushDispatchPc()
        const uint32_t at = h.next, next = (at + 1u) % static_cast<uint32_t>(h.pcs.size());
        h.pcs[at] = targetPc;
        h.next = next;
        if (next == 0u)
            h.wrapped = true;
    }
    const uint64_t suspendsBefore = g_eeSuspendCount;
    fn(rdram, ctx, this);
    const uint32_t pc = ctx->pc;
    if (isStopRequested() || pc == 0u)
        return false;
    if (pc == fallthroughPc)
        return true;
    if (pc == targetPc && g_eeSuspendCount == suspendsBefore) // a stub: done
    {
        ctx->pc = fallthroughPc;
        return true;
    }
    return false;
}

bool PS2Runtime::dispatchGuestBranchSlow(uint8_t *rdram,
                                     R5900Context *ctx,
                                     uint32_t targetPc,
                                     uint32_t sourcePc,
                                     uint32_t fallthroughPc,
                                     GuestBranchKind kind,
                                     const char *debugName)
{
    if (g_dispatchFast < 0)
        dispatchFastSetup(); // claude-gamefast
    g_shcRdram = rdram;
    const bool zoneLog = hotCache<bool, hotZoneLogRead>(); // claude-hotstatic
    const bool zoneWatch = zoneLog && rdram &&
                           (targetPc == 0x4fda20u || targetPc == 0x510d40u || targetPc == 0x4fc970u ||
                            targetPc == 0x506c90u || targetPc == 0x507620u || targetPc == 0x507660u ||
                            targetPc == 0x29b010u || targetPc == 0x4fca70u || targetPc == 0x4fcbb0u ||
                            targetPc == 0x4f7fb0u || targetPc == 0x4fc710u || targetPc == 0x4fc630u ||
                            targetPc == 0x233da0u || targetPc == 0x50b240u || targetPc == 0x50d370u);
    if (zoneWatch)
        zoneBefore(rdram, *ctx, targetPc, sourcePc);
    // claude-hotstatic: tick() returns at once without a probe file, and on the same frame for all but
    // every 4096th call (counted in g_tickCalls); skip the call in exactly those cases.
    if (!g_hotStaticsOn)
        live_probe::tick(rdram, g_ps2xFrameNo);
    else if (hotCache<bool, hotProbeFileRead>())
    {
        const uint32_t frame = g_ps2xFrameNo;
        if (frame == live_probe::g_lastCheckFrame && ((live_probe::g_tickCalls + 1u) & 0xFFFu) != 0u)
            ++live_probe::g_tickCalls;
        else
            live_probe::tick(rdram, frame);
    }
    const bool probeWatch = rdram && live_probe::watched(targetPc);
    if (probeWatch)
        live_probe::onCall(rdram, *ctx, targetPc, sourcePc, g_ps2xFrameNo, false);
    if (sourcePc == 0x409248u || sourcePc == 0x4092bcu)
        observeBattleCallback(rdram, *ctx, sourcePc, targetPc);


    const bool captureBattleExit = hotCache<bool, hotBattleExitRead>(); // claude-hotstatic
    if (captureBattleExit && rdram &&
        (kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall))
        observeBattleExit(rdram, *ctx, sourcePc, targetPc, kind == GuestBranchKind::IndirectCall);

    // Sample from the top-level battle callback before the guest can yield in its audio checks.
    if (sourcePc == 0x409248u && targetPc == 0x45f510u && rdram)
        recoverStalledVictoryAudio(*this, rdram, *ctx, GPR_U32(ctx, 4));

    if (sourcePc == 0x6b1fecu && targetPc == 0x6c6730u && rdram)
    {
        static const bool baselineReplay = fusionReplayPath() && std::getenv("PS2X_SHC_FUSION_REPLAY_BASELINE");
        if (!baselineReplay)
            recoverFusionAttack(rdram, GPR_U32(ctx, 4), GPR_U32(ctx, 5));
    }

    ctx->pc = targetPc;
    const bool isCall = (kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall);

    // Every inter-function transfer is also a deterministic EE safe point.
    // Backward edges inside generated functions use eeCheckpointDue(), while
    // this charge bounds straight-line call chains that have no local loop.
    const bool replay = hotCache<bool, hotReplayRead>(); // claude-hotstatic
    if (replay)
    {
        static unsigned transfers = 0;
        if (++transfers > (fusionReplayPath() ? 10000000u : 50000u))
            throw std::runtime_error("Replay exceeded the guest call limit at " +
                                     std::string(debugName ? debugName : "branch") +
                                     " from " + std::to_string(sourcePc));
        if (fusionReplayPath() && isCall && sourcePc >= 0x6c6730u && sourcePc < 0x6cde00u)
            std::fprintf(stderr, "[fusion:call] %08x>%08x\n", sourcePc, targetPc);
        if (isCall && sourcePc >= 0x4959f4u && sourcePc <= 0x495f90u)
            std::fprintf(stderr, "[replay:call] %08x>%08x\n", sourcePc, targetPc);
        // Skip per-frame battle effects, actor drawing and the camera update in
        // RAM-only replay. The capture does not include IOP or GPU device state.
        if (!fusionReplayPath() &&
            (sourcePc == 0x4729a4u || sourcePc == 0x4729ccu || sourcePc == 0x4729d8u))
        {
            ctx->pc = fallthroughPc;
            return true;
        }
    }
    // Idle skip (PS2X_SHC_IDLE_SKIP=0 disables): the main loop at 0x40A21C waits for the next frame by
    // calling 0x220400 (returns the vblank counter at gp-0x7DCC) until it reaches the frame interval.
    // Each pass credits only a few dozen EE cycles but costs the host timer, IOP and checkpoint work,
    // so emulated time - and with it the vblank interrupts - ran at about a third of real time.
    // While the game sits in that loop, credit a larger block per pass; the vblank deadline itself
    // is still held to real time by EeScheduler::processDueDeadlines.
    if (!replay && m_eeScheduler && targetPc == 0x220400u && sourcePc == 0x40a21cu)
    {
        static const uint32_t skipCycles = []
        {
            const char *v = std::getenv("PS2X_SHC_IDLE_SKIP");
            if (v && *v == '0')
                return 0u;
            const unsigned long n = v && *v ? std::strtoul(v, nullptr, 0) : 0ul;
            const uint32_t cycles = n > 1ul ? static_cast<uint32_t>(std::min<unsigned long>(n, 1u << 20)) : 16384u;
            std::fprintf(stderr, "[idle-skip] vblank wait at 0x40a21c credits %u EE cycles per pass (PS2X_SHC_IDLE_SKIP)\n", cycles);
            return cycles;
        }();
        if (skipCycles != 0u)
            m_eeScheduler->accountCycles(skipCycles);
    }
    if (!replay && m_eeScheduler && m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))
    {
        ++g_eeSuspendCount;
        return false;
    }

    if (!isCall)
    {
        if (!hasFunction(targetPc))
        {
            reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);
        }

        ctx->pc = targetPc;
        return false;
    }

    // claude-onelookup: the same table and overlay lookup as hasFunction(), once.
    RecompiledFunction foundFn = nullptr;
    if (g_oneLookupMode != 0)
    {
        uint32_t slot = 0u;
        if (generatedFunctionTableSlot(targetPc, slot))
            foundFn = g_ps2RecompiledFunctionTable[slot];
        if (foundFn == nullptr)
            foundFn = ps2x_overlay::find(m_memory.getRDRAM(), targetPc);
        if (g_oneLookupMode == 2)
        {
            const bool had = hasFunction(targetPc);
            ++g_oneLookupChecked;
            if (had != (foundFn != nullptr) && ++g_oneLookupBad <= 20u)
                std::fprintf(stderr, "[onelookup] check MISMATCH target=%08x hasFunction=%d found=%d\n", targetPc,
                             had ? 1 : 0, foundFn ? 1 : 0);
            if ((g_oneLookupChecked & ((1ull << 24) - 1u)) == 0u)
                std::fprintf(stderr, "[onelookup] check %llu calls, %llu mismatches\n",
                             static_cast<unsigned long long>(g_oneLookupChecked),
                             static_cast<unsigned long long>(g_oneLookupBad));
        }
    }
    if (g_oneLookupMode != 0 ? foundFn == nullptr : !hasFunction(targetPc))
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);

        const MissingFunctionPolicy policy = missingFunctionPolicy();

        if (policy == MissingFunctionPolicy::SkipCallDebug && isCall)
        {
            ctx->pc = fallthroughPc;
            return true;
        }

        if (policy == MissingFunctionPolicy::ContinueToTarget)
        {
            ctx->pc = targetPc;
            // if you need the app to keep open to open debug pannel change this to false
            return false;
        }

        return false;
    }

    RecompiledFunction targetFn;
    if (g_oneLookupMode == 1)
    {
        pushDispatchPc(targetPc); // as lookupFunction() does first
        targetFn = foundFn;
    }
    else
    {
        targetFn = lookupFunction(targetPc);
        if (g_oneLookupMode == 2 && targetFn != foundFn && ++g_oneLookupBad <= 20u)
            std::fprintf(stderr, "[onelookup] check MISMATCH target=%08x: lookupFunction gave another function\n", targetPc);
    }
    const uint32_t entryPc = ctx->pc;
    const uint64_t suspendsBefore = g_eeSuspendCount;
    const bool fusionReturn = sourcePc == 0x6cc888u && targetPc == 0x4ea7e0u && rdram;
    const uint32_t battle = fusionReturn ? GPR_U32(ctx, 4) : 0u;
    const uint32_t actorIndex = fusionReturn ? GPR_U32(ctx, 5) : 0u;
    targetFn(rdram, ctx, this);
    if (zoneWatch && ctx->pc == fallthroughPc)
        zoneAfter(rdram, *ctx, targetPc, sourcePc);
    if (probeWatch && ctx->pc == fallthroughPc)
        live_probe::onCall(rdram, *ctx, targetPc, sourcePc, g_ps2xFrameNo, true);
    if (rdram && ctx->pc == fallthroughPc && hotCache<bool, hotGyReturnFixRead>()) // claude-hotstatic
    {
        if (targetPc == 0x3f4cd0u && sourcePc == 0x3f829cu)
            g_gsRecord = static_cast<uint32_t>(_mm_cvtsi128_si32(ctx->r[2]));
        else if (targetPc == 0x3f8280u && sourcePc == 0x4fc674u)
            gyReturnFixAfterRecord(rdram, *ctx);
    }
    if (fusionReturn && ctx->pc == fallthroughPc)
        recoverFusionReturnPosition(rdram, ctx, battle, actorIndex);

    if (isStopRequested() || ctx->pc == 0u)
    {
        return false;
    }

    // A stub returns with pc still at its entry: that means "done". But a callee that was
    // paused at a safe point can also be left at its entry (a recursive call to itself).
    // Treating that as "done" resumed the caller with the callee's stack frame still in place,
    // and the caller later reloaded ra from the wrong slot (jumps into heap data).
    if (ctx->pc == entryPc && g_eeSuspendCount == suspendsBefore)
    {
        ctx->pc = fallthroughPc;
    }

    return ctx->pc == fallthroughPc;
}

void PS2Runtime::SignalException(R5900Context *ctx, PS2Exception exception)
{
    if (exception == EXCEPTION_INTEGER_OVERFLOW)
    {
        HandleIntegerOverflow(ctx);
        return;
    }

    raiseCop0Exception(ctx, static_cast<uint32_t>(exception),
                       exception == EXCEPTION_TLB_REFILL);
}

void PS2Runtime::executeVU0Microprogram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    (void)rdram;

    uint8_t *const vu0Code = m_memory.getVU0Code();
    uint8_t *const vu0Data = m_memory.getVU0Data();
    const uint32_t startPC = address & ~0x7u;

    if (!vu0Code || !vu0Data || startPC + 8u > PS2_VU0_CODE_SIZE)
    {
        seedVu0IdleSuccess(ctx);
        return;
    }

    m_vu0.reset();
    copyVu0ContextToState(ctx, m_vu0.state());
    m_vu0.execute(vu0Code, PS2_VU0_CODE_SIZE,
                  vu0Data, PS2_VU0_DATA_SIZE,
                  m_gs, &m_memory,
                  startPC, 0u, ctx->vu0_itop, 4096);
    copyVu0StateToContext(m_vu0.state(), ctx);
}

void PS2Runtime::vu0StartMicroProgram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    // VCALLMS and VCALLMSR both route here.
    executeVU0Microprogram(rdram, ctx, address);
}

void PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx)
{
    handleSyscall(rdram, ctx, 0);
}

void PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx, uint32_t encodedSyscallId)
{
    if (ctx->in_delay_slot)
    {
        throw std::runtime_error("Attempted to execute a syscall inside a branch delay slot! "
                                 "This breaks the atomic basic block model and is structurally unsupported by the emulator.");
    }

    const uint32_t syscallId = (encodedSyscallId != 0u)
                                   ? encodedSyscallId
                                   : getRegU32(ctx, 3); // $v1 / $3 is the EE kernel syscall number

    if (ps2_syscalls::dispatchNumericSyscall(syscallId, rdram, ctx, this))
    {
        return;
    }

    // God help you
    ps2_syscalls::TODO(rdram, ctx, this, encodedSyscallId);
}

void PS2Runtime::handleBreak(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_BREAKPOINT);
}

void PS2Runtime::drainCompletedDmacHandlers(uint8_t *rdram)
{
    for (uint32_t cause : m_memory.consumeCompletedDmacCauses())
    {
        ps2_syscalls::dispatchDmacHandlersForCause(rdram, this, cause);
    }
}

void PS2Runtime::handleTrap(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_TRAP);
}

void PS2Runtime::handleTLBR(uint8_t *rdram, R5900Context *ctx)
{
    uint32_t vpn = 0;
    uint32_t pfn = 0;
    uint32_t mask = 0;
    bool valid = false;

    const uint32_t index = ctx->cop0_index & 0x3Fu;
    if (!m_memory.tlbRead(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Preserve low ASID bits in EntryHi.
    ctx->cop0_entryhi = (ctx->cop0_entryhi & 0x00000FFFu) | (vpn & 0xFFFFF000u);
    ctx->cop0_entrylo0 = (ctx->cop0_entrylo0 & ~0x03FFFFC2u) |
                         ((pfn & 0x000FFFFFu) << 6) |
                         (valid ? 0x2u : 0u);
    ctx->cop0_pagemask = mask & 0x01FFE000u;
}

void PS2Runtime::handleTLBWI(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t index = ctx->cop0_index & 0x3Fu;
    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
    }
}

void PS2Runtime::handleTLBWR(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t entryCount = static_cast<uint32_t>(m_memory.tlbEntryCount());
    if (entryCount == 0)
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    const uint32_t wired = std::min(ctx->cop0_wired, entryCount - 1);
    uint32_t random = ctx->cop0_random % entryCount;
    if (random < wired)
    {
        random = wired;
    }

    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(random, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Keep COP0 bookkeeping in sync with the selected slot.
    ctx->cop0_index = (ctx->cop0_index & ~0x3Fu) | (random & 0x3Fu);
    ctx->cop0_random = (random <= wired) ? (entryCount - 1) : (random - 1);
}

void PS2Runtime::handleTLBP(uint8_t *rdram, R5900Context *ctx)
{
    const int32_t index = m_memory.tlbProbe(ctx->cop0_entryhi & 0xFFFFF000u);
    if (index >= 0)
    {
        ctx->cop0_index = (ctx->cop0_index & ~0x8000003Fu) |
                          (static_cast<uint32_t>(index) & 0x3Fu);
    }
    else
    {
        // MIPS sets probe failure bit (P) in Index[31].
        ctx->cop0_index |= 0x80000000u;
    }
}

void PS2Runtime::clearLLBit(R5900Context *ctx)
{
    // LL/SC reservation is tracked separately from COP0 Status.
    ctx->llbit = 0;
    ctx->lladdr = 0;
}

uint32_t PS2Runtime::alignGuestHeapValue(uint32_t value, uint32_t alignment)
{
    if (alignment == 0)
    {
        return value;
    }

    const uint32_t mask = alignment - 1u;
    if (value > (std::numeric_limits<uint32_t>::max() - mask))
    {
        return std::numeric_limits<uint32_t>::max();
    }
    return (value + mask) & ~mask;
}

bool PS2Runtime::isGuestHeapAlignmentValid(uint32_t alignment)
{
    return alignment != 0u && (alignment & (alignment - 1u)) == 0u;
}

uint32_t PS2Runtime::normalizeGuestHeapAlignment(uint32_t alignment)
{
    if (!isGuestHeapAlignmentValid(alignment))
    {
        return kGuestHeapDefaultAlignment;
    }
    return std::max(alignment, kGuestHeapDefaultAlignment);
}

uint32_t PS2Runtime::clampGuestHeapBase(uint32_t guestBase) const
{
    uint32_t normalized = guestBase;
    if (normalized >= PS2_RAM_SIZE)
    {
        normalized &= PS2_RAM_MASK;
    }
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    return std::min(normalized, hardLimit);
}

uint32_t PS2Runtime::clampGuestHeapLimit(uint32_t guestLimit) const
{
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    if (guestLimit == 0u || guestLimit > hardLimit)
    {
        return hardLimit;
    }
    return guestLimit;
}

void PS2Runtime::resetGuestHeapLocked(uint32_t guestBase, uint32_t guestLimit)
{
    uint32_t base = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    uint32_t limit = clampGuestHeapLimit(guestLimit);
    if (base == 0u)
    {
        const uint32_t fallbackBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
        base = alignGuestHeapValue(clampGuestHeapBase(fallbackBase), kGuestHeapDefaultAlignment);
    }

    if (limit <= base)
    {
        base = alignGuestHeapValue(clampGuestHeapBase(m_guestHeapSuggestedBase), kGuestHeapDefaultAlignment);
        limit = clampGuestHeapLimit(0u);
    }

    if (limit <= base)
    {
        base = 0u;
        limit = 0u;
    }

    m_guestHeapBlocks.clear();
    g_heapHint = 0u; // claude-heaphint
    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }
    if (heapIndexMode() != 0) // claude-gamefast
        g_heapIndex.reset(base, limit, PS2_RAM_SIZE);

    m_guestHeapBase = base;
    m_guestHeapEnd = base;
    m_guestHeapLimit = limit;
    m_guestHeapConfigured = true;
}

void PS2Runtime::ensureGuestHeapInitializedLocked()
{
    if (m_guestHeapConfigured)
    {
        return;
    }

    const uint32_t suggested = (m_guestHeapSuggestedBase == 0u) ? kGuestHeapDefaultBase : m_guestHeapSuggestedBase;
    resetGuestHeapLocked(suggested, clampGuestHeapLimit(0u));
}

// claude-heaphint (see patch_hint.py)
static uint64_t g_heapHintAllocs = 0u, g_heapHintSkipped = 0u, g_heapHintWalked = 0u, g_heapHintBad = 0u;
static int heapHintModeRead()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_HINT");
        const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
        std::fprintf(stderr, "[heap-hint] guest malloc starts at the first free block: %s (PS2X_GUEST_HEAP_HINT=%d)\n",
                     m == 0 ? "off" : (m == 2 ? "on, checked" : "on"), m);
        return m;
    }();
    return mode;
}

// claude-heapfast (see patch_heap.py)
static int guestHeapFastMode()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_FAST");
        const int m = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : 1;
        std::fprintf(stderr, "[guest-heap] free %s\n",
                     m == 0 ? "walks the whole block list (PS2X_GUEST_HEAP_FAST=0)"
                            : (m >= 2 ? "binary search + neighbour merge, checked against the full merge"
                                      : "binary search + neighbour merge"));
        return m;
    }();
    return mode;
}

int32_t PS2Runtime::findGuestHeapBlockIndexLocked(uint32_t guestAddr) const
{
    const uint32_t normalizedAddr = guestAddr & PS2_RAM_MASK;
    if (guestHeapFastMode() != 0)
    {
        // Blocks are sorted by address with no two at the same address.
        const auto it = std::lower_bound(m_guestHeapBlocks.begin(), m_guestHeapBlocks.end(), normalizedAddr,
                                         [](const GuestHeapBlock &b, uint32_t a) { return b.addr < a; });
        if (it != m_guestHeapBlocks.end() && it->addr == normalizedAddr && !it->free)
            return static_cast<int32_t>(it - m_guestHeapBlocks.begin());
        // Not found that way: fall through to the full walk (same answer as before either way).
    }
    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock &block = m_guestHeapBlocks[i];
        if (!block.free && block.addr == normalizedAddr)
        {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

// claude-gamefast
uint32_t PS2Runtime::allocateGuestBlockLocked(uint32_t size, uint32_t alignment)
{
    const int mode = heapIndexMode();
    if (mode == 0)
        return allocateGuestBlockOld(size, alignment);
    const uint32_t old = mode == 2 ? allocateGuestBlockOld(size, alignment) : 0u;
    uint32_t addr = 0u;
    if (size != 0u && size <= std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u))
    {
        const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
        addr = g_heapIndex.alloc(allocSize, normalizeGuestHeapAlignment(alignment));
        if (addr != 0u)
            m_guestHeapEnd = std::max(m_guestHeapEnd, addr + allocSize);
    }
    if (mode == 2)
        heapIndexCheck(old == addr, "malloc", old, addr);
    return addr;
}

uint32_t PS2Runtime::allocateGuestBlockOld(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    if (size > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    // claude-heaphint: start at the hint (no free block below it).
    const int hintMode = guestHeapFastMode() != 0 ? hotCache<int, heapHintModeRead>() : 0;
    const size_t walkStart = hintMode != 0 ? std::min(g_heapHint, m_guestHeapBlocks.size()) : 0u;
    if (hintMode == 2)
    {
        ++g_heapHintAllocs;
        g_heapHintSkipped += walkStart;
        g_heapHintWalked += m_guestHeapBlocks.size() - walkStart;
        for (size_t k = 0; k < walkStart; ++k)
        {
            if (m_guestHeapBlocks[k].free && ++g_heapHintBad <= 20u)
                std::fprintf(stderr, "[heap-hint] check MISMATCH: block %zu free below hint %zu\n", k, walkStart);
        }
        if ((g_heapHintAllocs & (g_heapHintAllocs - 1u)) == 0u && g_heapHintAllocs >= 1024u)
            std::fprintf(stderr, "[heap-hint] check %llu mallocs, %llu mismatches, blocks skipped %.1f / walked %.1f per malloc\n",
                         static_cast<unsigned long long>(g_heapHintAllocs), static_cast<unsigned long long>(g_heapHintBad),
                         static_cast<double>(g_heapHintSkipped) / static_cast<double>(g_heapHintAllocs),
                         static_cast<double>(g_heapHintWalked) / static_cast<double>(g_heapHintAllocs));
    }
    size_t firstFree = m_guestHeapBlocks.size();
    for (size_t i = walkStart; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock block = m_guestHeapBlocks[i];
        if (!block.free)
        {
            continue;
        }
        if (firstFree > i)
            firstFree = i;

        const uint64_t blockStart = block.addr;
        const uint64_t blockEnd = blockStart + static_cast<uint64_t>(block.size);
        const uint32_t alignedAddr = alignGuestHeapValue(block.addr, normalizedAlignment);
        if (alignedAddr < block.addr)
        {
            continue;
        }

        const uint64_t alignedStart = alignedAddr;
        if (alignedStart > blockEnd)
        {
            continue;
        }

        const uint64_t allocEnd = alignedStart + static_cast<uint64_t>(allocSize);
        if (allocEnd > blockEnd)
        {
            continue;
        }

        const uint32_t prefixSize = static_cast<uint32_t>(alignedStart - blockStart);
        const uint32_t suffixSize = static_cast<uint32_t>(blockEnd - allocEnd);

        std::vector<GuestHeapBlock> replacement;
        replacement.reserve(3);
        if (prefixSize > 0u)
        {
            replacement.push_back({block.addr, prefixSize, true});
        }
        replacement.push_back({alignedAddr, allocSize, false});
        if (suffixSize > 0u)
        {
            replacement.push_back({static_cast<uint32_t>(allocEnd), suffixSize, true});
        }

        const int heapMode = guestHeapFastMode();
        if (heapMode == 0)
        {
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i),
                                     replacement.begin(),
                                     replacement.end());
        }
        else
        {
            std::vector<GuestHeapBlock> oldWay;
            if (heapMode >= 2)
            {
                oldWay = m_guestHeapBlocks;
                oldWay.erase(oldWay.begin() + static_cast<std::ptrdiff_t>(i));
                oldWay.insert(oldWay.begin() + static_cast<std::ptrdiff_t>(i), replacement.begin(), replacement.end());
            }
            // claude-heapfast: the block becomes the first piece; only the others are inserted.
            m_guestHeapBlocks[i] = replacement[0];
            if (replacement.size() > 1u)
                m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i + 1u),
                                         replacement.begin() + 1, replacement.end());
            if (heapMode >= 2)
            {
                bool same = oldWay.size() == m_guestHeapBlocks.size();
                for (size_t k = 0; same && k < oldWay.size(); ++k)
                    same = oldWay[k].addr == m_guestHeapBlocks[k].addr && oldWay[k].size == m_guestHeapBlocks[k].size &&
                           oldWay[k].free == m_guestHeapBlocks[k].free;
                static uint64_t s_allocChecks = 0u, s_allocBad = 0u;
                ++s_allocChecks;
                if (!same)
                {
                    ++s_allocBad;
                    std::fprintf(stderr, "[guest-heap] ALLOC MISMATCH at block %zu\n", i);
                }
                if ((s_allocChecks & (s_allocChecks - 1u)) == 0u && s_allocChecks >= 1024u)
                    std::fprintf(stderr, "[guest-heap] %llu allocations checked, %llu mismatches\n",
                                 static_cast<unsigned long long>(s_allocChecks), static_cast<unsigned long long>(s_allocBad));
            }
        }

        m_guestHeapEnd = std::max(m_guestHeapEnd, static_cast<uint32_t>(allocEnd));
        if (hintMode != 0) // claude-heaphint: blocks below firstFree were not free and did not move
            g_heapHint = firstFree < i ? firstFree : (prefixSize > 0u ? i : i + 1u);
        return alignedAddr;
    }

    if (hintMode != 0)
        g_heapHint = firstFree;
    return 0u;
}

void PS2Runtime::coalesceGuestHeapLocked()
{
    if (m_guestHeapBlocks.empty())
    {
        return;
    }

    size_t i = 1;
    while (i < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &prev = m_guestHeapBlocks[i - 1];
        GuestHeapBlock &curr = m_guestHeapBlocks[i];
        const uint64_t prevEnd = static_cast<uint64_t>(prev.addr) + static_cast<uint64_t>(prev.size);
        if (prev.free && curr.free && prevEnd == curr.addr)
        {
            prev.size += curr.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

// claude-gamefast
void PS2Runtime::freeGuestBlockLocked(uint32_t guestAddr)
{
    const int mode = heapIndexMode();
    if (mode != 0)
    {
        const uint32_t addr = guestAddr & PS2_RAM_MASK;
        if (mode == 2)
        {
            const int32_t i = findGuestHeapBlockIndexLocked(guestAddr);
            const uint32_t size = i < 0 ? 0u : m_guestHeapBlocks[static_cast<size_t>(i)].size;
            heapIndexCheck(size == g_heapIndex.sizeOf(addr), "free", size, g_heapIndex.sizeOf(addr));
        }
        g_heapIndex.free(addr);
        if (mode == 1)
            return;
    }
    freeGuestBlockOld(guestAddr);
}

void PS2Runtime::freeGuestBlockOld(uint32_t guestAddr)
{
    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return;
    }

    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    const int mode = guestHeapFastMode();
    if (mode == 0)
    {
        coalesceGuestHeapLocked();
        g_heapHint = 0u; // claude-heaphint (the old path does not keep the hint)
        return;
    }
    // The rest of the list is already merged: only the neighbours can join this block.
    size_t i = static_cast<size_t>(index);
    if (i + 1u < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &cur = m_guestHeapBlocks[i];
        const GuestHeapBlock &next = m_guestHeapBlocks[i + 1u];
        if (next.free && static_cast<uint64_t>(cur.addr) + cur.size == next.addr)
        {
            cur.size += next.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i + 1u));
        }
    }
    if (i > 0u)
    {
        GuestHeapBlock &prev = m_guestHeapBlocks[i - 1u];
        const GuestHeapBlock &cur = m_guestHeapBlocks[i];
        if (prev.free && static_cast<uint64_t>(prev.addr) + prev.size == cur.addr)
        {
            prev.size += cur.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            --i; // claude-heaphint: the freed block is now the previous one
        }
    }
    g_heapHint = std::min(g_heapHint, i); // claude-heaphint
    if (mode >= 2)
    {
        static uint64_t s_checks = 0u, s_bad = 0u;
        const size_t before = m_guestHeapBlocks.size();
        bool sorted = true;
        for (size_t k = 1; k < before; ++k)
            sorted = sorted && m_guestHeapBlocks[k - 1u].addr < m_guestHeapBlocks[k].addr;
        coalesceGuestHeapLocked();
        ++s_checks;
        if (m_guestHeapBlocks.size() != before || !sorted)
        {
            ++s_bad;
            std::fprintf(stderr, "[guest-heap] MISMATCH after free 0x%08x: %zu blocks, full merge leaves %zu, sorted %d\n",
                         guestAddr, before, m_guestHeapBlocks.size(), sorted ? 1 : 0);
        }
        if ((s_checks & (s_checks - 1u)) == 0u && s_checks >= 1024u)
            std::fprintf(stderr, "[guest-heap] %llu frees checked, %llu mismatches, %zu blocks\n",
                         static_cast<unsigned long long>(s_checks), static_cast<unsigned long long>(s_bad), before);
    }
}

void PS2Runtime::configureGuestHeap(uint32_t guestBase, uint32_t guestLimit)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    uint32_t normalizedBase = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    if (normalizedBase == 0u)
    {
        normalizedBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
    }
    m_guestHeapSuggestedBase = normalizedBase;
    resetGuestHeapLocked(normalizedBase, guestLimit);
}

uint32_t PS2Runtime::guestMalloc(uint32_t size, uint32_t alignment)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    return allocateGuestBlockLocked(size, alignment);
}

uint32_t PS2Runtime::guestCalloc(uint32_t count, uint32_t size, uint32_t alignment)
{
    if (count == 0u || size == 0u)
    {
        return 0u;
    }
    if (count > (std::numeric_limits<uint32_t>::max() / size))
    {
        return 0u;
    }

    const uint32_t totalSize = count * size;
    const uint32_t guestAddr = guestMalloc(totalSize, alignment);
    if (guestAddr != 0u)
    {
        uint8_t *rdram = m_memory.getRDRAM();
        if (rdram)
        {
            uint32_t physAddr = guestAddr & PS2_RAM_MASK;
            if (physAddr + totalSize <= PS2_RAM_SIZE)
                std::memset(rdram + physAddr, 0, totalSize);
        }
    }

    return guestAddr;
}

uint32_t PS2Runtime::guestRealloc(uint32_t guestAddr, uint32_t newSize, uint32_t alignment)
{
    if (guestAddr == 0u)
    {
        return guestMalloc(newSize, alignment);
    }
    if (newSize == 0u)
    {
        guestFree(guestAddr);
        return 0u;
    }

    if (newSize > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t requestedSize = alignGuestHeapValue(newSize, kGuestHeapDefaultAlignment);

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();

    if (heapIndexMode() == 1) // claude-gamefast: the same steps as below
    {
        const uint32_t addr = guestAddr & PS2_RAM_MASK, had = g_heapIndex.sizeOf(addr);
        if (had == 0u)
            return 0u;
        if (g_heapIndex.resize(addr, requestedSize))
        {
            if (requestedSize > had)
                m_guestHeapEnd = std::max(m_guestHeapEnd, addr + requestedSize);
            return addr;
        }
        const uint32_t moved = allocateGuestBlockLocked(newSize, normalizedAlignment);
        if (moved == 0u)
            return 0u;
        if (uint8_t *rdram = m_memory.getRDRAM())
        {
            const uint32_t copyBytes = std::min(had, newSize), dst = moved & PS2_RAM_MASK;
            if (dst + copyBytes <= PS2_RAM_SIZE && addr + copyBytes <= PS2_RAM_SIZE)
                std::memmove(rdram + dst, rdram + addr, copyBytes);
        }
        freeGuestBlockLocked(addr);
        return moved;
    }

    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return 0u;
    }

    const size_t blockIndex = static_cast<size_t>(index);
    if (heapIndexMode() == 2) // claude-gamefast: the index does its in-place step too; the mallocs and frees below compare
    {
        const uint32_t addr = guestAddr & PS2_RAM_MASK, had = m_guestHeapBlocks[blockIndex].size;
        const bool room = blockIndex + 1u < m_guestHeapBlocks.size() && m_guestHeapBlocks[blockIndex + 1u].free &&
                          static_cast<uint64_t>(had) + m_guestHeapBlocks[blockIndex + 1u].size >= requestedSize;
        const bool stays = requestedSize <= had || room;
        heapIndexCheck(g_heapIndex.sizeOf(addr) == had && g_heapIndex.resize(addr, requestedSize) == stays, "realloc", addr, requestedSize);
    }
    const uint32_t oldAddr = m_guestHeapBlocks[blockIndex].addr;
    const uint32_t oldSize = m_guestHeapBlocks[blockIndex].size;

    if (requestedSize <= oldSize)
    {
        if (requestedSize < oldSize)
        {
            const uint32_t tailAddr = oldAddr + requestedSize;
            const uint32_t tailSize = oldSize - requestedSize;
            m_guestHeapBlocks[blockIndex].size = requestedSize;
            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u),
                                     GuestHeapBlock{tailAddr, tailSize, true});
            coalesceGuestHeapLocked();
            g_heapHint = 0u; // claude-heaphint
        }
        return oldAddr;
    }

    if (blockIndex + 1u < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &next = m_guestHeapBlocks[blockIndex + 1u];
        const uint64_t blockEnd = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].addr) +
                                  static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size);
        if (next.free && blockEnd == next.addr)
        {
            const uint64_t combined = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size) +
                                      static_cast<uint64_t>(next.size);
            if (combined >= requestedSize)
            {
                const uint32_t extraNeeded = requestedSize - m_guestHeapBlocks[blockIndex].size;
                m_guestHeapBlocks[blockIndex].size = requestedSize;
                if (next.size == extraNeeded)
                {
                    m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u));
                }
                else
                {
                    next.addr += extraNeeded;
                    next.size -= extraNeeded;
                }
                m_guestHeapEnd = std::max(m_guestHeapEnd, oldAddr + requestedSize);
                return oldAddr;
            }
        }
    }

    const uint32_t newAddr = allocateGuestBlockLocked(newSize, normalizedAlignment);
    if (newAddr == 0u)
    {
        return 0u;
    }

    uint8_t *rdram = m_memory.getRDRAM();
    if (rdram)
    {
        const uint32_t copyBytes = std::min(oldSize, newSize);
        uint32_t dstPhys = newAddr & PS2_RAM_MASK;
        uint32_t srcPhys = oldAddr & PS2_RAM_MASK;
        if (dstPhys + copyBytes <= PS2_RAM_SIZE && srcPhys + copyBytes <= PS2_RAM_SIZE)
            std::memmove(rdram + dstPhys, rdram + srcPhys, copyBytes);
    }

    freeGuestBlockLocked(oldAddr);
    return newAddr;
}

void PS2Runtime::guestFree(uint32_t guestAddr)
{
    if (guestAddr == 0u)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    freeGuestBlockLocked(guestAddr);
}

uint32_t PS2Runtime::guestHeapBase() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapBase : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapEnd() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapEnd : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapLimit() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapLimit : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::reserveAsyncCallbackStack(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
    uint32_t top = m_asyncCallbackStackTop;
    if (top > PS2_RAM_SIZE)
    {
        top = PS2_RAM_SIZE;
    }
    top &= ~(kGuestHeapDefaultAlignment - 1u);

    if (top <= allocSize)
    {
        return 0u;
    }

    uint32_t base = top - allocSize;
    base &= ~(normalizedAlignment - 1u);
    if (base < m_asyncCallbackStackFloor || base >= top)
    {
        return 0u;
    }

    m_asyncCallbackStackTop = base;
    return top - 0x10u;
}

uint8_t PS2Runtime::Load8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read8(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint16_t PS2Runtime::Load16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read16(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint32_t PS2Runtime::Load32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read32(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint64_t PS2Runtime::Load64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read64(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

__m128i PS2Runtime::Load128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read128(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return _mm_setzero_si128();
    }
}

void PS2Runtime::Store8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint8_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 1u, value, 0u, "WRITE8", ctx);
    try
    {
        m_memory.write8(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint16_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 2u, value, 0u, "WRITE16", ctx);
    try
    {
        m_memory.write16(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint32_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 4u, value, 0u, "WRITE32", ctx);
    try
    {
        m_memory.write32(vaddr, value);
        drainCompletedDmacHandlers(rdram);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint64_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 8u, value, 0u, "WRITE64", ctx);
    try
    {
        m_memory.write64(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, __m128i value)
{
    alignas(16) uint64_t _parts[2];
    _mm_storeu_si128(reinterpret_cast<__m128i *>(_parts), value);
    ps2TraceGuestWrite(rdram, vaddr, 16u, _parts[0], _parts[1], "WRITE128", ctx);
    try
    {
        m_memory.write128(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::kickGifDmaChainFromMMIO(uint8_t *rdram,
                                         R5900Context *ctx,
                                         uint32_t dPcrValue,
                                         uint32_t dStatValue,
                                         uint32_t tadr,
                                         uint32_t chcr)
{
    constexpr uint32_t D_PCR = 0x1000E020u;
    constexpr uint32_t D_STAT = 0x1000E010u;
    constexpr uint32_t GIF_TADR = 0x1000A030u;
    constexpr uint32_t GIF_CHCR = 0x1000A000u;

    ps2TraceGuestWrite(rdram, D_PCR, 4u, dPcrValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_PCR, dPcrValue);
    ps2TraceGuestWrite(rdram, D_STAT, 4u, dStatValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_STAT, dStatValue);
    ps2TraceGuestWrite(rdram, GIF_TADR, 4u, tadr, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(GIF_TADR, tadr);
    ps2TraceGuestWrite(rdram, GIF_CHCR, 4u, chcr, 0u, "WRITE32", ctx);
    if (m_memory.tryProcessNativeGifImageUploadChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    if (m_memory.tryProcessNativeGifPackedChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    m_memory.writeIORegister(GIF_CHCR, chcr);
    m_memory.processPendingTransfers();
    drainCompletedDmacHandlers(rdram);
}

void PS2Runtime::requestStop()
{
    m_stopRequested.store(true, std::memory_order_relaxed);
    if (m_eeScheduler)
    {
        m_eeScheduler->requestStop();
    }
}

bool PS2Runtime::isStopRequested() const
{
    return m_stopRequested.load(std::memory_order_relaxed);
}

EeScheduler &PS2Runtime::eeScheduler()
{
    return *m_eeScheduler;
}

const EeScheduler &PS2Runtime::eeScheduler() const
{
    return *m_eeScheduler;
}

void PS2Runtime::postEeEvent(EeEvent event)
{
    m_eeScheduler->postEvent(event);
}

bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    const bool replay = hotCache<bool, hotReplayRead>(); // claude-hotstatic
    const bool due = !replay && m_eeScheduler->checkpointDue(cycles);
    if (due)
    {
        ++g_eeSuspendCount;
    }
    return due;
}

[[noreturn]] void PS2Runtime::eeWaitVSyncTicks(uint32_t ticks, uint32_t resumePc)
{


    const uint64_t currentTick = m_eeScheduler->currentVSyncTick();
    const uint64_t waitTicks = std::max<uint64_t>(1u, ticks);
    m_eeScheduler->waitVSync(currentTick + waitTicks - 1u,
                             0,
                             [resumePc](R5900Context &context)
                             {
                                 context.pc = resumePc;
                             });
}

void PS2Runtime::addEeExitHandler(int threadId, uint32_t function, uint32_t argument)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers[threadId].push_back({function, argument});
}

std::vector<PS2Runtime::EeExitHandlerRegistration> PS2Runtime::takeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    auto it = m_eeExitHandlers.find(threadId);
    if (it == m_eeExitHandlers.end())
    {
        return {};
    }
    auto handlers = std::move(it->second);
    m_eeExitHandlers.erase(it);
    return handlers;
}

void PS2Runtime::removeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers.erase(threadId);
}

bool PS2Runtime::findEeSyscallOverride(uint32_t syscallNumber, uint32_t &handler) const
{
    std::lock_guard lock(m_eeKernelStateMutex);
    const auto it = m_eeSyscallOverrides.find(syscallNumber);
    if (it == m_eeSyscallOverrides.end())
    {
        return false;
    }
    handler = it->second;
    return true;
}

void PS2Runtime::setEeSyscallOverride(uint8_t *rdram, uint32_t syscallNumber, uint32_t handler)
{
    constexpr uint32_t kTableBase = 0x80011F80u & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
    const int64_t address = static_cast<int64_t>(kTableBase) + offset;

    std::lock_guard lock(m_eeKernelStateMutex);
    if (handler == 0u)
    {
        m_eeSyscallOverrides.erase(syscallNumber);
    }
    else
    {
        m_eeSyscallOverrides[syscallNumber] = handler;
    }
    if (!rdram || address < 0 || address + 4 > kMirrorLimit)
    {
        return;
    }
    const uint32_t guestAddress = static_cast<uint32_t>(address);
    std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
    if (handler == 0u)
    {
        m_eeSyscallMirrorAddresses.erase(guestAddress);
    }
    else
    {
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::initializeEeKernelState(uint8_t *rdram)
{
    if (!rdram)
    {
        return;
    }
    constexpr uint32_t kTableGuestBase = 0x80011F80u;
    constexpr uint32_t kTableBase = kTableGuestBase & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    constexpr uint32_t kProbeBase = 0x000002F0u;

    std::lock_guard lock(m_eeKernelStateMutex);
    for (const uint32_t address : m_eeSyscallMirrorAddresses)
    {
        const uint32_t zero = 0u;
        std::memcpy(rdram + address, &zero, sizeof(zero));
    }
    m_eeSyscallMirrorAddresses.clear();
    const uint32_t high = kTableGuestBase >> 16;
    const uint32_t low = kTableGuestBase & 0xFFFFu;
    std::memcpy(rdram + kProbeBase, &high, sizeof(high));
    std::memcpy(rdram + kProbeBase + 8u, &low, sizeof(low));
    m_eeSyscallMirrorAddresses.insert(kProbeBase);
    m_eeSyscallMirrorAddresses.insert(kProbeBase + 8u);

    for (const auto &[syscallNumber, handler] : m_eeSyscallOverrides)
    {
        const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
        const int64_t address = static_cast<int64_t>(kTableBase) + offset;
        if (address < 0 || address + 4 > kMirrorLimit)
        {
            continue;
        }
        const uint32_t guestAddress = static_cast<uint32_t>(address);
        std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::HandleIntegerOverflow(R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_INTEGER_OVERFLOW);
}

void PS2Runtime::run()
{
    if (const char *path = fusionReplayPath())
    {
        replayFusion(*this, path);
        return;
    }
    if (const char *path = gargoyleReplayPath())
    {
        replayGargoyle(*this, path);
        return;
    }
    m_stopRequested.store(false, std::memory_order_relaxed);
    ps2_stubs::resetSifState();
    resetIop();
    ps2_stubs::resetAudioStubState();
    ps2_stubs::resetMpegStubState();
    initializeEeKernelState(m_memory.getRDRAM());
    m_cpuContext.r[4] = _mm_setzero_si128();
    m_cpuContext.r[5] = _mm_setzero_si128();
    m_cpuContext.r[29] = _mm_set_epi64x(0, static_cast<int64_t>(PS2_RAM_SIZE - 0x10u));
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);
    m_debugRa.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)), std::memory_order_relaxed);
    m_debugSp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[29], 0)), std::memory_order_relaxed);
    m_debugGp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[28], 0)), std::memory_order_relaxed);

    RUNTIME_LOG("Starting execution at address 0x" << std::hex << m_cpuContext.pc << std::dec);

    // A blank image to use as a framebuffer
    Image blank = GenImageColor(FB_WIDTH, FB_HEIGHT, BLANK);
    Texture2D frameTex = LoadTextureFromImage(blank);
    // claude-release
    const bool smoothPicture = playerSwitch("PS2X_SMOOTH", true), tvAspect = playerSwitch("PS2X_ASPECT", true);
    if (smoothPicture)
        SetTextureFilter(frameTex, TEXTURE_FILTER_BILINEAR);
    std::fprintf(stderr, "[window] picture %s (PS2X_ASPECT), %s (PS2X_SMOOTH); F11 = full screen\n",
                 tvAspect ? "4:3 as on a TV" : "one to one", smoothPicture ? "smooth" : "sharp");
    bool pointerHidden = false;
    UnloadImage(blank);

    std::atomic<bool> gameThreadFinished{false};

    // Opt-in host memory watchpoint on guest RAM (PS2X_WATCH=<phys hex>,<len hex>); no-op otherwise.
    // PS2X_WATCH_ON_F10=1 defers arming until F10 is pressed (watching stack memory from boot is too slow).
    if (!std::getenv("PS2X_WATCH_ON_F10"))
    {
        ps2x_watch::arm(m_memory.getRDRAM(), m_memory.getGSVRAM());
    }

    std::thread gameThread([&]()
                           {
        ThreadNaming::SetCurrentThreadName("GameThread");
        try
        {
            m_eeScheduler->reset(m_memory.getRDRAM(), m_cpuContext);
            m_eeScheduler->run();
            saveBattleExit(m_memory, *m_eeScheduler, m_cpuContext);
            uint32_t pc = m_debugPc.load(std::memory_order_relaxed);
            RUNTIME_LOG("Game thread returned. PC=0x" << std::hex << pc
                      << " RA=0x" << static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)) << std::dec << std::endl);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Error during program execution: " << e.what() << std::endl;
            robustGameThreadFailed(e.what(), isStopRequested()); // claude-robust
        }
        catch (...)
        {
            std::cerr << "Error during program execution: unknown exception" << std::endl;
            robustGameThreadFailed("unknown exception", isStopRequested()); // claude-robust
        }
        gameThreadFinished.store(true, std::memory_order_release); });

    // PS2X_GSDUMP snapshots include the GS event history, which is paused by default.
    if (std::getenv("PS2X_GSDUMP"))
    {
        m_gs.setDebugHistoryPaused(false);
    }

    // Opt-in host sampling profiler (PS2X_PROFILE=<file>); no-op otherwise.
    ps2x_prof::start(reinterpret_cast<void *>(gameThread.native_handle()));

    uint64_t tick = 0;
    // Writes a PS2X_GSDUMP snapshot right away: GS VRAM (4 MB) to <file>, EE RAM to <file>.ram,
    // VU1 code+data to <file>.vu1, and GS registers plus recent GS events to <file>.txt.
    auto writeGsDump = [&](const char *gsPath)
    {
                const std::string gsName = ps2xGsDumpName(gsPath);
                // Waits for the MTVU worker and the draws still queued on the GS thread.
                ps2x_gsSyncAll();
                if (FILE *vf = std::fopen(gsName.c_str(), "wb"))
                {
                    std::fwrite(m_memory.getGSVRAM(), 1, PS2_GS_VRAM_SIZE, vf);
                    std::fclose(vf);
                }
                // Main RAM (32 MB) -> <file>.ram
                if (FILE *rf = std::fopen((gsName + ".ram").c_str(), "wb"))
                {
                    std::fwrite(m_memory.getRDRAM(), 1, 32u * 1024u * 1024u, rf);
                    std::fclose(rf);
                }
                // VU1 micro memory (16 KB) followed by VU1 data memory (16 KB) -> <file>.vu1
                if (FILE *uf = std::fopen((gsName + ".vu1").c_str(), "wb"))
                {
                    std::fwrite(m_memory.getVU1Code(), 1, 16u * 1024u, uf);
                    std::fwrite(m_memory.getVU1Data(), 1, 16u * 1024u, uf);
                    std::fclose(uf);
                }
                const std::string txtPath = gsName + ".txt";
                if (FILE *tf = std::fopen(txtPath.c_str(), "w"))
                {
                    const GSRegisters &pr = m_memory.gs();
                    std::fprintf(tf, "pmode=%llx smode2=%llx dispfb1=%llx display1=%llx dispfb2=%llx display2=%llx bgcolor=%llx\n",
                                 (unsigned long long)pr.pmode, (unsigned long long)pr.smode2, (unsigned long long)pr.dispfb1,
                                 (unsigned long long)pr.display1, (unsigned long long)pr.dispfb2, (unsigned long long)pr.display2,
                                 (unsigned long long)pr.bgcolor);
                    const GSDebugSnapshot snap = m_gs.getDebugSnapshot();
                    for (int c = 0; c < 2; ++c)
                    {
                        const GSContext &cx = snap.ctx[c];
                        std::fprintf(tf, "ctx%d frame fbp=%u fbw=%u psm=%u fbmsk=%08x zbuf zbp=%u psm=%u zmask=%d scissor=%u,%u-%u,%u test=%llx alpha=%llx\n",
                                     c, cx.frame.fbp, cx.frame.fbw, cx.frame.psm, cx.frame.fbmsk, cx.zbuf.zbp, cx.zbuf.psm, cx.zbuf.zmask ? 1 : 0,
                                     cx.scissor.x0, cx.scissor.y0, cx.scissor.x1, cx.scissor.y1,
                                     (unsigned long long)cx.test, (unsigned long long)cx.alpha);
                    }
                    std::fprintf(tf, "present w=%u h=%u displayFbp=%u sourceFbp=%u\n", snap.hostPresentationWidth,
                                 snap.hostPresentationHeight, snap.hostPresentationDisplayFbp, snap.hostPresentationSourceFbp);
                    for (const GSDebugHistoryEntry &e : m_gs.getDebugHistory())
                    {
                        std::fprintf(tf, "#%llu v=%llu f=%u kind=%u reg=%02x val=%llx", (unsigned long long)e.seq,
                                     (unsigned long long)e.vsyncTick, e.frameIndex, (unsigned)e.kind, e.reg,
                                     (unsigned long long)e.regValue);
                        if (e.kind == GSDebugEventKind::Draw)
                        {
                            std::fprintf(tf, " prim=%u tme=%d abe=%d ctxt=%d fbp=%u fbw=%u fpsm=%u fbmsk=%08x zbp=%u zpsm=%u zmask=%d tbp0=%u tbw=%u tpsm=%u tw=%u th=%u tfx=%u tcc=%u cbp=%u test=%llx alpha=%llx n=%u x=%.1f..%.1f y=%.1f..%.1f z=%.0f..%.0f a=%u..%u sc=%u,%u-%u,%u",
                                         (unsigned)e.prim.type, e.prim.tme, e.prim.abe, e.prim.ctxt, e.frame.fbp, e.frame.fbw, e.frame.psm, e.frame.fbmsk,
                                         e.zbuf.zbp, e.zbuf.psm, e.zbuf.zmask ? 1 : 0, e.tex0.tbp0, e.tex0.tbw, e.tex0.psm, e.tex0.tw, e.tex0.th, e.tex0.tfx, e.tex0.tcc, e.tex0.cbp,
                                         (unsigned long long)e.test, (unsigned long long)e.alpha, e.vertexCount, e.xMin, e.xMax, e.yMin, e.yMax, e.zMin, e.zMax,
                                         e.aMin, e.aMax, e.scissor.x0, e.scissor.y0, e.scissor.x1, e.scissor.y1);
                        }
                        else if (e.kind == GSDebugEventKind::Transfer)
                        {
                            std::fprintf(tf, " dbp=%u dbw=%u dpsm=%u dir=%u px=%u", e.bitbltbuf.dbp, e.bitbltbuf.dbw, e.bitbltbuf.dpsm, e.trxdir, e.transferPixels);
                        }
                        else if (e.kind == GSDebugEventKind::GifTag)
                        {
                            std::fprintf(tf, " nloop=%u flg=%u nreg=%u bytes=%u", e.gifNloop, e.gifFlg, e.gifNreg, e.gifSizeBytes);
                        }
                        else if (e.kind == GSDebugEventKind::Present)
                        {
                            std::fprintf(tf, " displayFbp=%u sourceFbp=%u %ux%u", e.displayFbp, e.sourceFbp, e.width, e.height);
                        }
                        std::fprintf(tf, "\n");
                    }
                    std::fclose(tf);
                }
                RUNTIME_LOG("[run:gsdump] wrote " << gsName << std::endl);
    };
    while (!isStopRequested() && !gameThreadFinished.load(std::memory_order_acquire))
    {
        if (IsKeyPressed(KEY_F10))
        {
            ps2x_watch::arm(m_memory.getRDRAM(), m_memory.getGSVRAM());
        }
        if (IsKeyPressed(KEY_F9) || g_ps2xAutoDumpRequest.exchange(false, std::memory_order_acq_rel))
        {
            if (const char *gsPath = std::getenv("PS2X_GSDUMP"))
            {
                ++g_gsDumpIndex;
                // The snapshot is written immediately, so it shows what is on screen now; the
                // next 3000 raw GIF packets follow in <file>.gif.
                std::fprintf(stderr, "[frame] snapshot %s at frame %u\n", ps2xGsDumpName(gsPath).c_str(), g_ps2xFrameNo);
                writeGsDump(gsPath);
                ps2x_gifHistoryWrite(ps2xGsDumpName(gsPath));
                ps2x_gifCaptureStart((ps2xGsDumpName(gsPath) + ".gif").c_str(), 3000u);
            }
        }
        PS2_IF_AGRESSIVE_LOGS({
            tick++;
            if ((tick % 120) == 0)
            {
                uint64_t curDma = m_memory.dmaStartCount();
                uint64_t curGif = m_memory.gifCopyCount();
                uint64_t curGs = m_memory.gsWriteCount();
                uint64_t curVif = m_memory.vifWriteCount();
                const GSRegisters &gs = m_memory.gs();
                const uint32_t dbgPc = m_debugPc.load(std::memory_order_relaxed);
                const uint32_t dbgRa = m_debugRa.load(std::memory_order_relaxed);
                const uint32_t dbgSp = m_debugSp.load(std::memory_order_relaxed);
                const uint32_t dbgGp = m_debugGp.load(std::memory_order_relaxed);
                const auto eeSnapshot = m_eeScheduler->snapshot();

                RUNTIME_LOG("[run:tick] tick=" << tick
                                               << " pc=0x" << std::hex << dbgPc
                                               << " ra=0x" << dbgRa
                                               << " sp=0x" << dbgSp
                                               << " gp=0x" << dbgGp
                                               << " dispfb1=0x" << gs.dispfb1
                                               << " display1=0x" << gs.display1
                                               << " pmode=0x" << gs.pmode << " smode2=0x" << gs.smode2
                                               << " dispfb2=0x" << gs.dispfb2 << " display2=0x" << gs.display2
                                               << std::dec
                                               << " activeThreads=" << eeSnapshot.threads.size()
                                               << " dma=" << curDma
                                               << " gif=" << curGif
                                               << " gsw=" << curGs
                                               << " vif=" << curVif
                                               << std::endl);
                if (std::getenv("PS2X_SIFDIAG"))
                {
                    for (const auto &t : eeSnapshot.threads)
                    {
                        RUNTIME_LOG("[run:thr] id=" << t.id << " st=" << static_cast<int>(t.status)
                                                    << " wait=" << static_cast<int>(t.waitReason) << "/" << t.waitId
                                                    << " prio=" << t.currentPriority << std::hex
                                                    << " pc=0x" << t.pc << " ra=0x" << t.ra << " entry=0x" << t.entry
                                                    << std::dec << " wakeups=" << t.wakeupCount
                                                    << " depth=" << t.invocationDepth << " topKind=" << t.topInvocationKind
                                                    << std::hex << " basePc=0x" << t.baseContextPc << std::dec
                                                    << " pendingInv=" << t.pendingInvocations << std::hex << " s0=0x" << t.dbgRegs[0]
                                                    << " s1=0x" << t.dbgRegs[1] << " v0=0x" << t.dbgRegs[2] << " v1=0x" << t.dbgRegs[3]
                                                    << std::dec << std::endl);
                    }
                    for (const auto &s : eeSnapshot.semaphores)
                    {
                        RUNTIME_LOG("[run:sema] id=" << s.id << " count=" << s.count << " max=" << s.maxCount
                                                     << " waiters=" << s.waiters << std::endl);
                    }
                    const uint8_t *rd = m_memory.getRDRAM();
                    if (const char *dumpPath = std::getenv("PS2X_DUMPRAM"); dumpPath && tick == static_cast<uint64_t>(std::atoi(std::getenv("PS2X_DUMPTICK") ? std::getenv("PS2X_DUMPTICK") : "1200")))
                    {
                        if (FILE *df = std::fopen(dumpPath, "wb"))
                        {
                            std::fwrite(rd, 1, 32u * 1024u * 1024u, df);
                            std::fclose(df);
                            RUNTIME_LOG("[run:dump] wrote " << dumpPath << std::endl);
                        }
                    }
                    // PS2X_GSDUMP=<file>, then press F9 (or set PS2X_GSDUMPTICK=<tick>): write GS VRAM (4 MB) to <file>
                    // and the GS registers plus the last ~512 GS events as text to <file>.txt.
                    if (const char *gsPath = std::getenv("PS2X_GSDUMP"); gsPath && std::getenv("PS2X_GSDUMPTICK") && tick == static_cast<uint64_t>(std::atoi(std::getenv("PS2X_GSDUMPTICK"))))
                    {
                        ++g_gsDumpIndex;
                        writeGsDump(gsPath);
                    }
                    auto w = [&](uint32_t a) { uint32_t v; std::memcpy(&v, rd + (a & 0x1FFFFFFu), 4); return v; };
                    RUNTIME_LOG("[run:shc] fio busy=0x" << std::hex << w(0x43FC60) << " en=0x" << w(0x43FC58)
                                                        << " blk=0x" << w(0x43FA88) << " last=0x" << w(0x43FC84)
                                                        << " q=0x" << w(0x44A428) << " t0irq=" << std::dec << w(0x43FE9C)
                                                        << std::hex << " T0mode=0x" << m_memory.readIORegister(0x10000010)
                                                        << " T0cnt=0x" << m_memory.readIORegister(0x10000000)
                                                        << " T0cmp=0x" << m_memory.readIORegister(0x10000020)
                                                        << " imask=0x" << m_memory.readIORegister(0x1000F010)
                                                        << std::dec << std::endl);
                    for (uint32_t headAddr : {0x43FE98u, 0x43FE94u})
                    {
                        uint32_t node = w(headAddr);
                        for (int n = 0; n < 12 && node != 0u; ++n)
                        {
                            const uint32_t c = w(node + 0xC);
                            RUNTIME_LOG("[run:task] list=0x" << std::hex << headAddr << " node=0x" << node
                                                             << " type=" << (w(node + 4) & 0xFF) << " flags=0x" << (w(node + 8) & 0xFF)
                                                             << " target=0x" << c << " tid=" << (c ? w(c) : 0u)
                                                             << " cnt=" << std::dec << w(node + 0x10) << " period=" << w(node + 0x14)
                                                             << " runs=" << w(node + 0x18) << std::endl);
                            node = w(node);
                        }
                    }
                }

            }
        });
        uint32_t presentWidth = FB_WIDTH;
        uint32_t presentHeight = DEFAULT_DISPLAY_HEIGHT;
        const auto loopStarted = std::chrono::steady_clock::now(); // claude-show
        g_show.changed = false;
        UploadFrame(frameTex, this, presentWidth, presentHeight);
        static bool panelAllowed = []
        {
            const char *v = std::getenv("PS2X_PANEL");
            return !(v && (v[0] == '0' || v[0] == 'n'));
        }();
        if (!showOnNew() || g_show.mustDraw(loopStarted))
        {
        ++g_show.draws;
        g_show.lastDraw = loopStarted;
        BeginDrawing();
        ClearBackground(BLACK);
        const float srcWidth = static_cast<float>(std::max<uint32_t>(1u, presentWidth));
        const float srcHeight = static_cast<float>(std::max<uint32_t>(1u, presentHeight));
        const float screenWidth = static_cast<float>(GetScreenWidth());
        const float screenHeight = static_cast<float>(GetScreenHeight());
        // claude-release: a TV shows 512 and 640 pixels a row equally wide
        const float shapeWidth = tvAspect ? 4.0f : srcWidth, shapeHeight = tvAspect ? 3.0f : srcHeight;
        const float scale = std::min(screenWidth / shapeWidth, screenHeight / shapeHeight);
        const float dstWidth = shapeWidth * scale;
        const float dstHeight = shapeHeight * scale;
        const float inset = smoothPicture ? 0.5f : 0.0f; // smooth: no texel from beside the picture
        const Rectangle srcRect{inset, inset, srcWidth - 2.0f * inset, srcHeight - 2.0f * inset};
        const Rectangle dstRect{
            (screenWidth - dstWidth) * 0.5f,
            (screenHeight - dstHeight) * 0.5f,
            dstWidth,
            dstHeight};
        DrawTexturePro(frameTex, srcRect, dstRect, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        // claude-release: the game's own flag for "waiting for a disc" (Stubs/CD.cpp, kDiscStateAddr)
        if (const uint8_t *ram = m_memory.getRDRAM())
        {
            uint32_t disc = 0u;
            std::memcpy(&disc, ram + 0x43FC68u, sizeof(disc));
            static double since = 0.0;
            if (disc == 0u)
                since = GetTime();
            else if (GetTime() - since > 1.0)
            {
                const char *text = "Press Ctrl+F7 to change the disc, then confirm";
                const int size = std::max(16, static_cast<int>(dstHeight / 24.0f)), w = MeasureText(text, size);
                const int x = (GetScreenWidth() - w) / 2, y = static_cast<int>(dstRect.y + dstHeight) - 2 * size;
                DrawRectangle(x - size / 2, y - size / 4, w + size, size + size / 2, Color{0, 0, 0, 200});
                DrawText(text, x, y, size, RAYWHITE);
            }
        }
        if (m_debugUiInitialized && m_debugUiDrawCallback && panelAllowed)
        {
            const int frames = ImGui::GetFrameCount();
            m_debugUiDrawCallback(*this, m_debugUiUserData);
            g_show.panel = ImGui::GetFrameCount() != frames; // the F1 panel is open
        }
        else
            g_show.panel = false;
        // claude-release: PS2X_PANEL=never keeps players out of the debug panel
        static const bool panelNever = std::getenv("PS2X_PANEL") && std::getenv("PS2X_PANEL")[0] == 'n';
        panelAllowed = !panelNever && (panelAllowed || IsKeyPressed(KEY_F1));
        if (IsKeyPressed(KEY_F11)) // claude-release
            ToggleBorderlessWindowed();
        const bool hide = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) && !g_show.panel;
        if (hide != pointerHidden)
        {
            pointerHidden = hide;
            if (hide)
                HideCursor();
            else
                ShowCursor();
        }
        EndDrawing();
        }
        else
            PollInputEvents(); // EndDrawing does this otherwise
        if (showOnNew())
            g_show.wait(loopStarted);

        // claude-safety: not in the middle of a save.
        static long long closeAskedMs = 0;
        const long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
        if (WindowShouldClose() && closeAskedMs == 0)
            closeAskedMs = nowMs;
        if (closeAskedMs != 0 &&
            (nowMs - g_ps2xMcWriteMs.load(std::memory_order_relaxed) >= 2000 || nowMs - closeAskedMs >= 10000))
        {
            RUNTIME_LOG("[run] window close requested, breaking out of loop");
            requestStop();
            break;
        }
    }

    requestStop();
    if (gameThread.joinable())
    {
        gameThread.join();
    }
    ps2x_mtvuShutdown();

    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }
    UnloadTexture(frameTex);
    CloseWindow();

    if (isExperimentalVram(m_memory.getGSVRAM()))
    {
        ps2x_gsSyncAll();
        reportExperimentalGpu();
    }
    RUNTIME_LOG("[run] exiting loop");
}
