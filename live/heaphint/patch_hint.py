# patch_hint.py: guest malloc starts its first-fit walk at the first free block (claude-heaphint).
# Writes this folder's ps2_runtime_fusion.cpp from claude-hotstatic's.
#
# allocateGuestBlockLocked walks the address-sorted block list from block 0 on every guest malloc and
# takes the first free block the request fits in. Every allocated block on the way is skipped at once
# (`if (!block.free) continue;`), and most of the list's front is allocated. A hint now records an
# index below which no block is free; the walk starts there, so it visits the same free blocks in the
# same order and picks the same block.
#
# The hint (held under the guest heap mutex, like the list):
# * reset to 0 whenever the list is rebuilt (start-up, configureGuestHeap) or changed by realloc's
#   shrink path (which inserts a free tail and runs the full merge);
# * after a malloc: the first free block the walk met, or, when that was the block it used, that index
#   (a free prefix piece stays there) or the next one; after a failed malloc, the first free block met
#   (or the list end);
# * after a free: min(hint, the index of the freed block after merging with its neighbours).
# Realloc's grow-in-place path only shortens or removes the free block right after a used one, which
# keeps the rule (no block below the hint becomes free).
#
# PS2X_GUEST_HEAP_HINT=0: walk from block 0 (hotstatic). =2: check mode: every malloc first verifies
# that no block below the hint is free ("[heap-hint] check ..."), and counts the blocks skipped.
# PS2X_GUEST_HEAP_FAST=0 (heapfast's old path) also walks from block 0.
#
# Also (replay diagnostic only): the Fusion RAM replay (PS2X_SHC_FUSION_REPLAY) prints a hash of the
# whole guest RAM each frame ("[fusion:ramhash]"), used to compare game-code builds byte for byte.
from pathlib import Path

here = Path(__file__).resolve().parent
work = here.parent
s = (work / 'claude-hotstatic' / 'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
assert 'claude-heaphint' not in s


def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:80], s.count(old))
    s = s.replace(old, new)


sub('''static thread_local uint64_t g_eeSuspendCount = 0u;
''', '''static thread_local uint64_t g_eeSuspendCount = 0u;
// claude-heaphint (see patch_hint.py): no guest heap block below g_heapHint is free. Guarded by
// m_guestHeapMutex.
static size_t g_heapHint = 0u;
''')
sub('''// claude-heapfast (see patch_heap.py)
static int guestHeapFastMode()
{''', '''// claude-heaphint (see patch_hint.py)
static uint64_t g_heapHintAllocs = 0u, g_heapHintSkipped = 0u, g_heapHintWalked = 0u, g_heapHintBad = 0u;
static int heapHintModeRead()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_HINT");
        const int m = !v || !v[0] ? 1 : (v[0] == '0' ? 0 : (v[0] == '2' ? 2 : 1));
        std::fprintf(stderr, "[heap-hint] guest malloc starts at the first free block: %s (PS2X_GUEST_HEAP_HINT=%d)\\n",
                     m == 0 ? "off" : (m == 2 ? "on, checked" : "on"), m);
        return m;
    }();
    return mode;
}

// claude-heapfast (see patch_heap.py)
static int guestHeapFastMode()
{''')

# Resets: the list is rebuilt.
sub('''    m_loadedModules.clear();
    m_guestHeapBlocks.clear();''', '''    m_loadedModules.clear();
    m_guestHeapBlocks.clear();
    g_heapHint = 0u; // claude-heaphint''')
sub('''    m_guestHeapBlocks.clear();
    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }''', '''    m_guestHeapBlocks.clear();
    g_heapHint = 0u; // claude-heaphint
    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }''')

# The walk.
sub('''    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock block = m_guestHeapBlocks[i];
        if (!block.free)
        {
            continue;
        }
''', '''    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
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
                std::fprintf(stderr, "[heap-hint] check MISMATCH: block %zu free below hint %zu\\n", k, walkStart);
        }
        if ((g_heapHintAllocs & (g_heapHintAllocs - 1u)) == 0u && g_heapHintAllocs >= 1024u)
            std::fprintf(stderr, "[heap-hint] check %llu mallocs, %llu mismatches, blocks skipped %.1f / walked %.1f per malloc\\n",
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
''')
sub('''        m_guestHeapEnd = std::max(m_guestHeapEnd, static_cast<uint32_t>(allocEnd));
        return alignedAddr;
    }

    return 0u;
}''', '''        m_guestHeapEnd = std::max(m_guestHeapEnd, static_cast<uint32_t>(allocEnd));
        if (hintMode != 0) // claude-heaphint: blocks below firstFree were not free and did not move
            g_heapHint = firstFree < i ? firstFree : (prefixSize > 0u ? i : i + 1u);
        return alignedAddr;
    }

    if (hintMode != 0)
        g_heapHint = firstFree;
    return 0u;
}''')

# Free: the freed block (after merging) is the only new free block.
sub('''    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    const int mode = guestHeapFastMode();
    if (mode == 0)
    {
        coalesceGuestHeapLocked();
        return;
    }''', '''    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    const int mode = guestHeapFastMode();
    if (mode == 0)
    {
        coalesceGuestHeapLocked();
        g_heapHint = 0u; // claude-heaphint (the old path does not keep the hint)
        return;
    }''')
sub('''        if (prev.free && static_cast<uint64_t>(prev.addr) + prev.size == cur.addr)
        {
            prev.size += cur.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }''', '''        if (prev.free && static_cast<uint64_t>(prev.addr) + prev.size == cur.addr)
        {
            prev.size += cur.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            --i; // claude-heaphint: the freed block is now the previous one
        }
    }
    g_heapHint = std::min(g_heapHint, i); // claude-heaphint''')

# Realloc's shrink path: inserts a free tail and runs the full merge.
sub('''            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u),
                                     GuestHeapBlock{tailAddr, tailSize, true});
            coalesceGuestHeapLocked();''', '''            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u),
                                     GuestHeapBlock{tailAddr, tailSize, true});
            coalesceGuestHeapLocked();
            g_heapHint = 0u; // claude-heaphint''')

# Replay diagnostic (PS2X_SHC_FUSION_REPLAY only): each frame line also carries a hash of the whole
# guest RAM, so two builds' replays can be compared byte for byte (claude-inline's check).
sub('''            g_ps2xFrameNo = frame;
            std::fprintf(stderr, "[fusion:replay] frame=%u mode=%u step=%u flags=%02x/%02x "
                                 "effect=%08x/%08x/%08x timer=%f route=%u/%u\\n", frame, ram[actor + 0xb8],''', '''            g_ps2xFrameNo = frame;
            {
                uint64_t h = 1469598103934665603ull; // claude-heaphint: RAM hash for build comparisons
                for (size_t k = 0; k < PS2_RAM_SIZE; k += 8)
                {
                    uint64_t w;
                    std::memcpy(&w, ram + k, 8);
                    h = (h ^ w) * 1099511628211ull;
                }
                std::fprintf(stderr, "[fusion:ramhash] frame=%u %016llx\\n", frame, static_cast<unsigned long long>(h));
            }
            std::fprintf(stderr, "[fusion:replay] frame=%u mode=%u step=%u flags=%02x/%02x "
                                 "effect=%08x/%08x/%08x timer=%f route=%u/%u\\n", frame, ram[actor + 0xb8],''')

(here / 'ps2_runtime_fusion.cpp').write_text(s, encoding='utf-8')
print('wrote', here / 'ps2_runtime_fusion.cpp')
