# Writes ps2_runtime_fusion.cpp: claude-gtlite's runtime (the live one) with a faster guest free.
#
# Play profile (gsbattle, battles): guestFree is 7.8% of the game thread. Every free looked the
# block up by walking the whole block list and then walked the whole list again to merge free
# neighbours (coalesceGuestHeapLocked, 6.9% self). The list is sorted by address and always fully
# merged (it starts as one free block; allocation splits a free block into free/used/free pieces
# whose outer neighbours are used; realloc's shrink path still merges the whole list), so:
#   - the block is found by binary search on its address (linear search if that misses), and
#   - after a free, only the freed block's two neighbours can be free and touching; they are merged.
# Same block list as before after every call, so the game gets the same addresses.
# PS2X_GUEST_HEAP_FAST=0 = old code; =2 = new code, then the old full merge as a check, which
# logs "[guest-heap] MISMATCH" if it still finds something to merge.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gtlite' / 'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''int32_t PS2Runtime::findGuestHeapBlockIndexLocked(uint32_t guestAddr) const
{
    const uint32_t normalizedAddr = guestAddr & PS2_RAM_MASK;
    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)''',
    '''// claude-heapfast (see patch_heap.py)
static int guestHeapFastMode()
{
    static const int mode = []
    {
        const char *v = std::getenv("PS2X_GUEST_HEAP_FAST");
        const int m = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : 1;
        std::fprintf(stderr, "[guest-heap] free %s\\n",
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
    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)''')

sub('''    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    coalesceGuestHeapLocked();
}''',
    '''    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    const int mode = guestHeapFastMode();
    if (mode == 0)
    {
        coalesceGuestHeapLocked();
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
        }
    }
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
            std::fprintf(stderr, "[guest-heap] MISMATCH after free 0x%08x: %zu blocks, full merge leaves %zu, sorted %d\\n",
                         guestAddr, before, m_guestHeapBlocks.size(), sorted ? 1 : 0);
        }
        if ((s_checks & (s_checks - 1u)) == 0u && s_checks >= 1024u)
            std::fprintf(stderr, "[guest-heap] %llu frees checked, %llu mismatches, %zu blocks\\n",
                         static_cast<unsigned long long>(s_checks), static_cast<unsigned long long>(s_bad), before);
    }
}''')

(here / 'ps2_runtime_fusion.cpp').write_text(src, encoding='utf-8')
print('wrote ps2_runtime_fusion.cpp (guest heap fast free)')
