# Patches this folder's GS_FRONTEND.cpp (after patch_reap.py): the GS thread reuses the page
# footprint of the previous draw when the draw state is the same.
#
# Battle profile: for every draw the GS thread worked out which VRAM pages it writes and reads
# (drawFootprint) and whether it samples its own render target (samplesOwnTarget), together about
# 8% of its time (addToPlan, bufferPageCount, markPages, needsJoin). Both depend only on the draw's
# GSContext (frame, Z buffer, scissor, TEX0, CLAMP, TEST) and PRIM.TME, never on its vertices, and
# runs of draws share one state. The last result is kept with a byte copy of that state; a draw
# whose GSContext bytes and TME are identical gets the same result without recomputing it (a
# different padding byte only costs a recomputation). PS2X_GS_FOOT_CACHE=0 recomputes every time.
from pathlib import Path

here = Path(__file__).resolve().parent
path = here / 'GS_FRONTEND.cpp'
src = path.read_text(encoding='utf-8')
assert 'claude-gsbattle: frees finished command batches' in src, 'run patch_reap.py first'
assert 'claude-gsbattle: footprint cache' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''        // A CPU draw that can run on the helpers.
        void queueDraw(const GSPrimitiveBatch &b)
        {
            Footprint f;
            drawFootprint(b, f);
''',
    '''        // claude-gsbattle: footprint cache (see patch_foot.py).
        static bool footCacheEnabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FOOT_CACHE");
                const bool enabled = !(v && v[0] == '0');
                std::cerr << "[gs-foot] draw footprints " << (enabled ? "reused while the draw state is unchanged" : "computed for every draw (PS2X_GS_FOOT_CACHE=0)") << std::endl;
                return enabled;
            }();
            return on;
        }
        struct FootCache
        {
            bool valid = false;
            bool tme = false;
            bool ownKnown = false;
            bool own = false;
            GSContext ctx{};
            Footprint f;
        };
        FootCache m_foot;
        FootCache &footEntry(const GSPrimitiveBatch &b)
        {
            const bool tme = b.state.prim.tme;
            if (!footCacheEnabled() || !m_foot.valid || m_foot.tme != tme ||
                std::memcmp(&m_foot.ctx, &b.state.context, sizeof(GSContext)) != 0)
            {
                m_foot.valid = true;
                m_foot.tme = tme;
                std::memcpy(&m_foot.ctx, &b.state.context, sizeof(GSContext));
                m_foot.f = {};
                drawFootprint(b, m_foot.f);
                m_foot.ownKnown = false;
            }
            return m_foot;
        }
        const Footprint &footprintOf(const GSPrimitiveBatch &b)
        {
            return footEntry(b).f;
        }
        bool ownTargetOf(const GSPrimitiveBatch &b)
        {
            FootCache &e = footEntry(b);
            if (!e.ownKnown)
            {
                e.own = samplesOwnTarget(b);
                e.ownKnown = true;
            }
            return e.own;
        }

        // A CPU draw that can run on the helpers.
        void queueDraw(const GSPrimitiveBatch &b)
        {
            const Footprint f = footprintOf(b);
''')

sub('''                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                Footprint f;
                                drawFootprint(c.batch, f);
''',
    '''                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f = footprintOf(c.batch);
''')

sub('''                            flushGpu();
                            if (samplesOwnTarget(c.batch))
                            {
                                Footprint f;
                                drawFootprint(c.batch, f);
''',
    '''                            flushGpu();
                            if (ownTargetOf(c.batch))
                            {
                                const Footprint f = footprintOf(c.batch);
''')

path.write_text(src, encoding='utf-8')
print('patched GS_FRONTEND.cpp (footprint cache)')
