"""GS_FRONTEND_swarm.cpp: patch_show.py's version with claude-swmisc/patch_misc.py on top (built with vu_swarm.py and rt_swarm.py)"""
from pathlib import Path
import shutil,subprocess,sys
h=Path(__file__).resolve().parent; m=h.parent/'claude-swmisc'; subprocess.run([sys.executable,'-I',str(h/'patch_show.py')],check=True)
subprocess.run([sys.executable,'-I',str(m/'patch_misc.py')],check=True); shutil.copyfile(m/'GS_FRONTEND_misc.cpp',h/'GS_FRONTEND_swarm.cpp')
# after the review of 2026-12-29
s=(h/'GS_FRONTEND_swarm.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
# another source only counts when it stands in for a buffer that is shown (as copySource in the CPU backend decides)
sub("""                        if (marked.hasPreferredSource && !s.whole)
""","""                        if (marked.hasPreferredSource && marked.preferredDestFbp != (marked.dispfb1 & 0x1FFu) && marked.preferredDestFbp != (marked.dispfb2 & 0x1FFu))
                            marked.hasPreferredSource = false;
                        if (marked.hasPreferredSource && !s.whole)
""")
# strips the GS thread could not finish: the helpers are woken once, after all of them
sub("""                // claude-menusprite: draw strips no helper has taken yet (as a helper would).
""","""                // claude-menusprite: draw strips no helper has taken yet (as a helper would).
                bool left = false;
""")
sub("""                    if (m_stripDone[s].load(std::memory_order_seq_cst) < m_posted.load(std::memory_order_relaxed))
                        wakeHelpers();
                    ++m_stats.stolenStrips;
                }
""","""                    if (m_stripDone[s].load(std::memory_order_seq_cst) < m_posted.load(std::memory_order_relaxed))
                        left = true;
                    ++m_stats.stolenStrips;
                }
                if (left)
                    wakeHelpers();
""")
# the number of the picture that was shown, not of the newest one
sub("""uint32_t ps2x_gsHeldFlips()
{
""","""uint64_t ps2x_gsShownSeq()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend ? backend->shownSeq() : 0u;
}

uint32_t ps2x_gsHeldFlips()
{
""")
sub("""        uint64_t snapSeq()
        {
""","""        uint64_t shownSeq()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_lastPresentSeq;
        }
        uint64_t snapSeq()
        {
""")
(h/'GS_FRONTEND_swarm.cpp').write_text(s,encoding='utf-8')
# claude-swring: ring work that follows ring work in one go; swarm2 = with it
subprocess.run([sys.executable,'-I',str(h.parent/'claude-swring'/'patch_chain.py'),str(h/'GS_FRONTEND_swarm.cpp')],check=True); shutil.copyfile(h.parent/'claude-swring'/'GS_FRONTEND_x.cpp',h/'GS_FRONTEND_swarm2.cpp')
