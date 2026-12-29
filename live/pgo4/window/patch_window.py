"""ps2_runtime_fusion.cpp (here) from claude-show's: a latched picture that is the one already in the texture is not copied, compared or uploaded again.
Needs GS_FRONTEND_misc.cpp. PS2X_SHOW_SAME=0 = off."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; src=Path(sys.argv[1]) if len(sys.argv)>1 else h.parent/'claude-show'/'ps2_runtime_fusion.cpp'
s=src.read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("void ps2x_gsWaitSnap(uint64_t after, uint32_t ms);\n","""void ps2x_gsWaitSnap(uint64_t after, uint32_t ms);
// claude-swmisc (GS_FRONTEND.cpp): the latched picture; the number goes up when it differs from the one before.
uint64_t ps2x_gsLatchedPicture(uint32_t &width, uint32_t &height, uint32_t &displayFbp, uint32_t &sourceFbp, bool &preferred);
""")
sub("""        std::vector<uint8_t> shown;
""","""        std::vector<uint8_t> shown;
        uint64_t uploaded = 0u; // claude-swmisc: ps2x_gsLatchedPicture's number of the picture in the texture, 0 = none
""")
sub("""    bool usedPreferredDisplaySource = false;
    if (!rt->gs().copyLatchedHostPresentationFrame(s_scratch,
""","""    bool usedPreferredDisplaySource = false;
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
""")
sub("""    std::fill(s_uploadBuffer.begin(), s_uploadBuffer.end(), 0u);
    if (!s_scratch.empty() && width""","""    if (!same) // claude-swmisc: else it is in the texture already
        std::fill(s_uploadBuffer.begin(), s_uploadBuffer.end(), 0u);
    if (!same && !s_scratch.empty() && width""")
sub("""        else if (g_show.shown != s_uploadBuffer) // claude-show
        {
""","""        else if (!same && g_show.shown != s_uploadBuffer) // claude-show
        {
""")
sub("""            g_show.lastChange = std::chrono::steady_clock::now();
        }
""","""            g_show.lastChange = std::chrono::steady_clock::now();
        }
        g_show.uploaded = picture; // claude-swmisc: what the texture holds now, uploaded just now or before
""")
(h/'ps2_runtime_fusion.cpp').write_text(s,encoding='utf-8')
# after the review of 2026-12-29: the number of the picture taken, so that a newer one behind a waiting flip is looked at next
s=(h/'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
sub("""uint64_t ps2x_gsSnapSeq();
""","""uint64_t ps2x_gsSnapSeq();
uint64_t ps2x_gsShownSeq();
""")
sub("""        rt->gs().latchHostPresentationFrame();
        s_lastPresentationTick = currentTick;
""","""        rt->gs().latchHostPresentationFrame();
        if (const uint64_t shown = snapSeq != 0u ? ps2x_gsShownSeq() : 0u)
            g_show.seq = shown;
        s_lastPresentationTick = currentTick;
""")
(h/'ps2_runtime_fusion.cpp').write_text(s,encoding='utf-8')
