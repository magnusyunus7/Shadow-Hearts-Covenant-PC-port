"""GS_FRONTEND_wake.cpp from claude-lean/GS_FRONTEND.cpp: the drawing helpers sleep instead of spinning, only as many are woken as there is work for,
strips stopped by the same ring work are passed over. PS2X_GS_WAKE=0 = old waiting. The launcher sets strips of 16 rows (PS2X_GS_BAND_SHIFT=4, was 3)."""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h.parent/'claude-lean'/'GS_FRONTEND.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""        static int helperSpin()
        {
""","""        // claude-wake: a helper with nothing to do sleeps at once, and new work wakes only as many as can use it.
        // PS2X_GS_WAKE=0 = every run wakes them all, and they spin before they sleep (PS2X_GS_SPIN, PS2X_GS_BLOCK_SPIN).
        static bool wakeFew()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_WAKE");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-wake] waking only the drawing helpers needed %s, strips of %d rows\\n",
                             enabled ? "on" : "off (PS2X_GS_WAKE=0)", 1 << asyncBandShift());
                return enabled;
            }();
            return on;
        }

        static int helperSpin()
        {
""")
sub('return v && *v ? std::max(0, std::atoi(v)) : 256;','return v && *v ? std::max(0, std::atoi(v)) : wakeFew() ? 0 : 256;')
sub('return v && *v ? std::max(0, std::atoi(v)) : 2000;','return v && *v ? std::max(0, std::atoi(v)) : wakeFew() ? 0 : 2000;')
sub("""        void wakeHelpers()
        {
""","""        // The most helpers that can work on a run at once: its strips, and few when it is small.
        static uint32_t needOf(const PostedRun &run)
        {
            if (run.op != RingOp::None)
                return 1u;
            uint32_t work = 0;
            for (const RunDraw &d : run.draws)
                work += static_cast<uint32_t>(_mm_popcnt_u32(d.strips));
            return std::min({1u + work / 8u, static_cast<uint32_t>(_mm_popcnt_u32(run.stripUnion)) + 1u, 16u});
        }
        // ... on the runs posted from r on. Finished ring work lets the strips go on with those.
        uint32_t needFrom(uint64_t r)
        {
            uint32_t need = 1u;
            for (const uint64_t end = m_posted.load(std::memory_order_seq_cst); r < end && need < 8u; ++r)
                need = std::max(need, needOf(m_ring[r % kRingSize]));
            return need;
        }
        // Whoever is awake looks at m_wake before going to sleep, so nothing new is missed.
        void wakeSome(uint32_t need)
        {
            if (need >= m_helpers.size())
            {
                wakeHelpers();
                return;
            }
            m_wake.fetch_add(1u, std::memory_order_seq_cst);
            while (need--)
                m_wake.notify_one();
        }
        void wakeHelpers()
        {
""")
sub("""            run.opState.store(2u, std::memory_order_seq_cst);
            wakeHelpers();
""","""            // Counted first: once the state says done, strips can finish later runs and their slots can be filled again.
            const uint32_t need = wakeFew() ? needFrom(r + 1u) : 0u;
            run.opState.store(2u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
""")
sub("""            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();
            ++m_opCount[static_cast<int>(op)];
""","""            m_posted.store(index + 1u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(1u);
            else
                wakeHelpers();
            ++m_opCount[static_cast<int>(op)];
""")
sub("""            m_posted.store(index + 1u, std::memory_order_seq_cst);
            wakeHelpers();
            ++m_stats.runs;
""","""            const uint32_t need = wakeFew() ? needOf(slot) : 0u;
            m_posted.store(index + 1u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
            ++m_stats.runs;
""")
sub("""                    while (m_stripDone[s].load(std::memory_order_acquire) < m_posted.load(std::memory_order_acquire))
                    {
""","""                    for (uint64_t at; (at = m_stripDone[s].load(std::memory_order_acquire)) < m_posted.load(std::memory_order_acquire);)
                    {
                        // Stopped by the same ring work as an earlier strip: whoever brings the last strip there does it.
                        if (at == heldAt)
                            break;
""")
sub("""                        const bool moved = drawStrip(s, cache);
""","""                        uint64_t held = ~0ull;
                        const bool moved = drawStrip(s, cache, &held);
""")
sub("""                            blocked = true;
                            break;
""","""                            blocked = true;
                            if (wakeFew())
                                heldAt = held;
                            break;
""")
sub("""                bool pending = false, blocked = false;
""","""                bool pending = false, blocked = false;
                uint64_t heldAt = ~0ull;
""")
sub("""        bool drawStrip(uint32_t s, GSMem::TexturePageCache &cache)
        {
""","""        // held: the ring work that stopped it; left alone when nothing did.
        bool drawStrip(uint32_t s, GSMem::TexturePageCache &cache, uint64_t *held = nullptr)
        {
""")
sub("""                if (run.op != RingOp::None && run.opState.load(std::memory_order_acquire) != 2u && !doRingOp(run, r))
                    return r != start;
""","""                if (run.op != RingOp::None && run.opState.load(std::memory_order_acquire) != 2u && !doRingOp(run, r))
                {
                    if (held)
                        *held = r;
                    return r != start;
                }
""")
# the helpers get a name, as the other threads have
sub("""            ps2x_prof::registerCurrentThread("gshelper");
""","""            ps2x_prof::registerCurrentThread("gshelper");
            SetThreadDescription(GetCurrentThread(), L"GSHelper");
""",2)
sub("""// claude-lean
#include <smmintrin.h>
""","""extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void *, const wchar_t *);
// claude-lean
#include <smmintrin.h>
""")
(h/'GS_FRONTEND_wake.cpp').write_text(s,encoding='utf-8')
