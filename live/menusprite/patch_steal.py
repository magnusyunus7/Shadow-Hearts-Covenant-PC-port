# Writes GS_FRONTEND.cpp: claude-shardsplit's GS frontend (the live one) where the GS thread, when it
# has to wait for the draw helpers (a fence before a texture upload, CLUT load, ...), draws the row
# strips nobody has picked up yet itself instead of only waiting.
#
# In-game menu: per frame the game uploads ~350 small textures into the frame buffer's alpha byte and
# draws one small sprite from each, so the GS thread fences ~350 times per frame, each time for a
# draw of a few hundred pixels that has to wake a helper first. Now the GS thread takes free strips
# the same way a helper does (the strip's busy flag, compare-exchange), so each strip is still drawn
# by one thread at a time, its runs in posting order, with a texture page cache of its own that is
# invalidated before every run like the helpers' caches. Same pixels. PS2X_GS_FENCE_STEAL=0 = wait
# only (old).
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-shardsplit' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')
assert 'claude-menusprite' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                uint64_t v = m_stripDone[s].load(std::memory_order_acquire);''',
    '''        // claude-menusprite: PS2X_GS_FENCE_STEAL=0 = the GS thread only waits at fences (old).
        static bool fenceSteal()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FENCE_STEAL");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-steal] GS thread draws waiting strips at fences %s\\n",
                             enabled ? "on" : "off (PS2X_GS_FENCE_STEAL=0)");
                return enabled;
            }();
            return on;
        }

        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
            if (fenceSteal() && !m_helpers.empty())
            {
                // claude-menusprite: draw strips no helper has taken yet (as a helper would).
                for (uint32_t s = 0; s < kStrips; ++s)
                {
                    if (m_stripDone[s].load(std::memory_order_acquire) >= target)
                        continue;
                    bool expected = false;
                    if (!m_stripBusy[s].compare_exchange_strong(expected, true, std::memory_order_acq_rel))
                        continue;
                    drawStrip(s, m_stealCache);
                    m_stripBusy[s].store(false, std::memory_order_seq_cst);
                    ++m_stats.stolenStrips;
                }
            }
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                uint64_t v = m_stripDone[s].load(std::memory_order_acquire);''')

sub('''        std::atomic<bool> m_fenceWaiting{false};''',
    '''        std::atomic<bool> m_fenceWaiting{false};
        GSMem::TexturePageCache m_stealCache; // claude-menusprite: the GS thread's cache for stolen strips''')

sub('''            uint64_t smallRuns = 0;
            uint64_t runs = 0,''', '''            uint64_t smallRuns = 0;
            uint64_t stolenStrips = 0; // claude-menusprite: strips the GS thread drew at fences
            uint64_t runs = 0,''')
sub('''                      << " small=" << m_stats.smallRuns''', '''                      << " small=" << m_stats.smallRuns
                      << " stolen=" << m_stats.stolenStrips''')

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'GS_FRONTEND.cpp')
