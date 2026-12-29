"""GS_FRONTEND_x.cpp from claude-wake/GS_FRONTEND_swarm.cpp (or argv[1]): ring work followed directly by more ring work is done in one go,
so that the strips stop once and not at every upload. PS2X_GS_CHAIN=0 = one at a time, as before."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; src=Path(sys.argv[1]) if len(sys.argv)>1 else h.parent/'claude-wake'/'GS_FRONTEND_swarm.cpp'; s=src.read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""        // Ring work at index r: true once done. Only the thread that finds every strip there does it.
        bool doRingOp(PostedRun &run, uint64_t r)
        {
""","""        // claude-swring: PS2X_GS_CHAIN=0 = the strips stop at every piece of ring work, also when more follows directly.
        static bool chainOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_CHAIN");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ring] ring work that follows ring work is done %s\\n",
                             enabled ? "in the same go" : "one at a time (PS2X_GS_CHAIN=0)");
                return enabled;
            }();
            return on;
        }

        // Ring work at index r: true once done. Only the thread that finds every strip there does it.
        bool doRingOp(PostedRun &run, uint64_t r)
        {
""")
sub("""            if (!run.opState.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel))
                return expected == 2u;
            const auto t0 = std::chrono::steady_clock::now();
""","""            if (!run.opState.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel))
                return expected == 2u;
            runRingOp(run);
            // claude-swring: no strip can pass r before its state says done, so the ring work posted directly after it has every strip
            // there as well and is nobody else's. Each state is set before r's, so the strips go through all of it without a stop.
            uint64_t last = r;
            if (chainOn())
                while (last + 1u < m_posted.load(std::memory_order_seq_cst) && last - r < kRingSize / 2u)
                {
                    PostedRun &next = m_ring[(last + 1u) % kRingSize];
                    if (next.op == RingOp::None)
                        break;
                    runRingOp(next);
                    next.opState.store(2u, std::memory_order_seq_cst);
                    ++last;
                }
            // Counted first: once the state says done, strips can finish later runs and their slots can be filled again.
            const uint32_t need = wakeFew() ? needFrom(last + 1u) : 0u;
            run.opState.store(2u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
            return true;
        }
        void runRingOp(PostedRun &run)
        {
            const auto t0 = std::chrono::steady_clock::now();
""")
sub("""                std::memory_order_relaxed);
            // Counted first: once the state says done, strips can finish later runs and their slots can be filled again.
            const uint32_t need = wakeFew() ? needFrom(r + 1u) : 0u;
            run.opState.store(2u, std::memory_order_seq_cst);
            if (wakeFew())
                wakeSome(need);
            else
                wakeHelpers();
            return true;
        }
""","""                std::memory_order_relaxed);
        }
""")
(h/'GS_FRONTEND_x.cpp').write_text(s,encoding='utf-8')
