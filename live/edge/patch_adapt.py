"""patch_adapt.py <in> <out>: front end, over patch_skip and patch_align: full-screen sprites go to the helpers (ps2x_gsRowSprite in GS_CPU_BACKEND) only while the drawing is
behind, else to the graphics chip. Behind = the drawing threads have had work without a pause for PS2X_GS_LATE_MS (25), and for PS2X_GS_LATE_HOLD_MS (250) after that.
PS2X_GS_ROW_SPRITE=0 = the chip draws them all and nothing is drawn 8 pixels at a time, 1 = this (default), 2 = always the helpers, 3 = at random (tests)."""
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
sub("bool ps2x_gsSpriteDoesNothing(const GSPrimitiveBatch &batch); // claude-swboss\n","bool ps2x_gsSpriteDoesNothing(const GSPrimitiveBatch &batch); // claude-swboss\nbool ps2x_gsRowSprite(const GSPrimitiveBatch &batch);\nint ps2x_gsRowMode();\n")
sub("""                            if (c.batch.vertexCount == 0u || ps2x_gsSpriteDoesNothing(c.batch))
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
""","""                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            // claude-swboss
                            const bool isSprite = c.batch.state.prim.type == GS_PRIM_SPRITE;
                            if (isSprite && ps2x_gsSpriteDoesNothing(c.batch))
                            {
                                ++m_rowCount[2];
                                ++executed;
                                continue;
                            }
                            const bool byRows = isSprite && ps2x_gsRowSprite(c.batch) && rowsNow();
                            if (byRows)
                                ++m_rowCount[0];
                            if (auto sprite = byRows ? std::nullopt : prepareGpuSprite(c.batch))
                            {
                                ++m_rowCount[1];
""")
sub("""        void workerLoopAsync()
        {
""","""        // claude-swboss. All of this is the GS thread's.
        static std::chrono::steady_clock::duration envMs(const char *name, int def)
        {
            const char *v = std::getenv(name);
            return std::chrono::milliseconds(v && *v ? std::max(0, std::atoi(v)) : def);
        }
        // Is this full-screen sprite for the helpers? Both ways work on the same memory and this one goes the way of every other draw, so any may follow the other.
        bool rowsNow()
        {
            const int mode = ps2x_gsRowMode();
            if (mode != 1)
            {
                if (mode == 3)
                {
                    m_rowRandom = m_rowRandom * 1103515245u + 12345u;
                    return ((m_rowRandom >> 20) & 1u) != 0u;
                }
                return mode == 2;
            }
            static const auto late = envMs("PS2X_GS_LATE_MS", 25), hold = envMs("PS2X_GS_LATE_HOLD_MS", 250);
            const auto now = std::chrono::steady_clock::now();
            if (now - m_busyFrom >= late)
                m_lateUntil = now + hold;
            return now < m_lateUntil;
        }
        // A batch of commands was taken; waited: there was none before it. With the helpers done as well, everything had come to rest.
        void noteStart(bool waited)
        {
            if (waited && doneRuns() >= m_posted.load(std::memory_order_relaxed))
                m_busyFrom = std::chrono::steady_clock::now();
        }
        // Every ten seconds or so: where the full-screen sprites went.
        void rowReport(std::chrono::steady_clock::time_point now, bool last)
        {
            if (!last && now - m_rowReported < std::chrono::seconds(10))
                return;
            if (m_rowCount[0] + m_rowCount[1] + m_rowCount[2] != 0u)
                std::fprintf(stderr, "[gs-row] full-screen sprites in %.1f s: %u by the helpers, %u by the graphics chip; %u without effect left out\\n",
                             std::chrono::duration<double>(now - m_rowReported).count(), m_rowCount[0], m_rowCount[1], m_rowCount[2]);
            m_rowCount[0] = m_rowCount[1] = m_rowCount[2] = 0u;
            m_rowReported = now;
        }
        uint32_t m_rowCount[3]{}, m_rowRandom = 1u;
        std::chrono::steady_clock::time_point m_busyFrom = std::chrono::steady_clock::now(), m_lateUntil{}, m_rowReported = m_busyFrom;

        void workerLoopAsync()
        {
""")
sub("""                    m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                    if (m_queue.empty() && m_stop)
                        break;
                    batch.swap(m_queue);
                }
                const auto batchStart = std::chrono::steady_clock::now();
                m_stats.idleSec += std::chrono::duration<double>(batchStart - m_batchEnd).count();
                m_spaceCv.notify_all();
                uint64_t executed = 0;
                // claude-lean
""","""                    waited = m_queue.empty();
                    m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                    if (m_queue.empty() && m_stop)
                        break;
                    batch.swap(m_queue);
                }
                const auto batchStart = std::chrono::steady_clock::now();
                m_stats.idleSec += std::chrono::duration<double>(batchStart - m_batchEnd).count();
                m_spaceCv.notify_all();
                noteStart(waited);
                rowReport(batchStart, false);
                uint64_t executed = 0;
                // claude-lean
""")
a=s.index("        void workerLoopAsync()"); b=s.index("            for (;;)\n            {\n                {\n                    std::unique_lock",a)
s=s[:b]+"            bool waited = true;\n"+s[b:]
b=s.index("            maybePrintStats(true);\n            stopAsyncHelpers();",a); s=s[:b]+"            rowReport(std::chrono::steady_clock::now(), true);\n"+s[b:]
Path(sys.argv[2]).write_text(s,encoding='utf-8')
