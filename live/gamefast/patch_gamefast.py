# patch_gamefast.py: this folder's ps2_runtime_fusion.cpp and PS2_MEMORY.cpp from claude-robust's and claude-vu1mt's.
#  - guest malloc/free/realloc keep a list of the free blocks only (heap_index.h). PS2X_GUEST_HEAP_INDEX=0 = as before,
#    2 = both, compared.
#  - dispatchGuestBranch(): a short path for an ordinary call; everything special (probes, replays, the game fixes tied
#    to one call) takes the old function, now dispatchGuestBranchSlow(). PS2X_FAST_DISPATCH=0 = always the old one.
#  - advanceEeTimers(): the usual case (cycles added, no timer due) is a few instructions; the rest is its own function.
from pathlib import Path
here = Path(__file__).resolve().parent
work = here.parent


def rep(s, a, b, n=1):
    assert s.count(a) == n, (s.count(a), a)
    return s.replace(a, b)


s = (work / 'claude-robust' / 'ps2_runtime_fusion.cpp').read_bytes().decode('utf-8').replace('\r\n', '\n')
# The old functions get a second declaration each, without touching the shared header.
s = rep(s, '#include "ps2_runtime.h"\n', '''// claude-gamefast: second declarations next to the originals, so the shared header stays as it is.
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
''')
s = rep(s, 'static size_t g_heapHint = 0u;\n', '''static size_t g_heapHint = 0u;
// claude-gamefast (patch_gamefast.py). Guarded by m_guestHeapMutex.
static GuestHeapIndex g_heapIndex;
static int heapIndexMode()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_INDEX");
        const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
        std::fprintf(stderr, "[heap-index] guest malloc looks at %s (PS2X_GUEST_HEAP_INDEX=%d)\\n",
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
        std::fprintf(stderr, "[heap-index] check MISMATCH %s %08x %08x\\n", what, a, b);
    if ((checks & (checks - 1u)) == 0u && checks >= 1024u)
        std::fprintf(stderr, "[heap-index] check %llu calls, %llu differ, %zu free blocks\\n", static_cast<unsigned long long>(checks),
                     static_cast<unsigned long long>(bad), g_heapIndex.freeAddr.size());
}
''')
s = rep(s, '''    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }
''', '''    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }
    if (heapIndexMode() != 0) // claude-gamefast
        g_heapIndex.reset(base, limit, PS2_RAM_SIZE);
''')
s = rep(s, 'uint32_t PS2Runtime::allocateGuestBlockLocked(uint32_t size, uint32_t alignment)\n{\n', '''// claude-gamefast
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
''')
s = rep(s, 'void PS2Runtime::freeGuestBlockLocked(uint32_t guestAddr)\n{\n', '''// claude-gamefast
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
''')
s = rep(s, '''    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return 0u;
    }

    const size_t blockIndex = static_cast<size_t>(index);
''', '''    if (heapIndexMode() == 1) // claude-gamefast: the same steps as below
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
''')

s = rep(s, 'bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram,\n', '''// claude-gamefast: calls that need more than "look it up and run it" (see dispatchGuestBranchSlow), by low address bits.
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
    std::fprintf(stderr, "[dispatch] short path for ordinary guest calls: %s (PS2X_FAST_DISPATCH)\\n", ok ? "on" : "off");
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
''')
s = rep(s, '''    g_shcRdram = rdram;
    const bool zoneLog = hotCache<bool, hotZoneLogRead>(); // claude-hotstatic
''', '''    if (g_dispatchFast < 0)
        dispatchFastSetup(); // claude-gamefast
    g_shcRdram = rdram;
    const bool zoneLog = hotCache<bool, hotZoneLogRead>(); // claude-hotstatic
''')
(here / 'ps2_runtime_fusion.cpp').write_bytes(s.encode('utf-8'))

m = (work / 'claude-vu1mt' / 'PS2_MEMORY.cpp').read_bytes().decode('utf-8').replace('\r\n', '\n')
m = rep(m, '#include "runtime/ps2_memory.h"\n', '''// claude-gamefast: a second declaration next to the original (patch_gamefast.py).
#define advanceEeTimers advanceEeTimersSlow(uint64_t) noexcept; uint32_t advanceEeTimers
#include "runtime/ps2_memory.h"
#undef advanceEeTimers
''')
m = rep(m, 'uint32_t PS2Memory::advanceEeTimers(uint64_t eeCycles) noexcept\n{\n', '''// claude-gamefast: batching on, nothing pending and no timer due = only add the cycles; all else as before.
uint32_t PS2Memory::advanceEeTimers(uint64_t eeCycles) noexcept
{
    const uint64_t pending = g_eeTimerPending + eeCycles;
    if (g_eeTimerBatchCache == 1 && eeCycles != 0u && !g_eeTimerFlushing && !g_gifFqcClearPending && g_eeTimerDeferredMask == 0u &&
        pending < g_eeTimerHorizon)
    {
        g_eeTimerPending = pending;
        return 0u;
    }
    return advanceEeTimersSlow(eeCycles);
}

uint32_t PS2Memory::advanceEeTimersSlow(uint64_t eeCycles) noexcept
{
''')
(here / 'PS2_MEMORY.cpp').write_bytes(m.encode('utf-8'))
print('patched')
