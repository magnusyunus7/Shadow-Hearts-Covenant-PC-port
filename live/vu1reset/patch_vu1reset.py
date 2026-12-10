# patch_vu1reset.py: VU1 scheduler state cleared only when something may have written it
# (claude-vu1reset). Copies claude-kickbulk/vu_core.cpp here and patches it.
#
# Every VU1 run (VU1Interpreter::execute) starts with resetScheduler(), which cleared the
# interpreter's timing model: flag, store and VF/VI/ACC write pipelines, ready and latest-write
# cycles per register lane - about 4 KB, about 2% of the VU1 worker's time. Those arrays are only
# written inside run(), by interpreted instructions and by the hand-over from a translated program to
# the interpreter. A translated program that runs to its end (all runs in the bench) writes none of
# them: it returns with "everything committed", and the flushPipelines() after it finds nothing
# pending. So after a full clear they stay clear until something is interpreted.
# One interpreter (g_schedClean) is known clear: set by a full clear, dropped at the start of every
# run(), set again only when that run was a translated program that ran to its end. resetScheduler()
# skips the array clear for it (VU1 only). The commit gate and the scalar state are reset as before.
# PS2X_VU1_LAZY_RESET: 1 (default) = on, 0 = clear every run (as before), 2 = on plus a check that the
# skipped arrays are byte for byte as the last full clear left them, and every 64th fresh run goes
# through the interpreter instead of its translated program (so clears after interpreted work are
# exercised too).
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-kickbulk' / 'vu_core.cpp').read_text(encoding='utf-8')
assert 'claude-vu1reset' not in s

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep('''void VU1Interpreter::resetScheduler()
{''', '''// claude-vu1reset (see patch_vu1reset.py)
namespace
{
    int lazyResetRead()
    {
        const char *v = std::getenv("PS2X_VU1_LAZY_RESET");
        const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
        std::fprintf(stderr, "[vu1-reset] VU1 scheduler arrays %s (PS2X_VU1_LAZY_RESET=%d)@@NL@@",
                     mode == 0 ? "cleared every run (as before)" : mode == 2 ? "cleared only after interpreted work, with check"
                                                                            : "cleared only after interpreted work",
                     mode);
        return mode;
    }
    const int g_lazyReset = lazyResetRead();
    std::atomic<const void *> g_schedClean{nullptr};
    std::vector<uint8_t> g_schedSnapshot; // check mode: the arrays' bytes after the last full clear
    uint64_t g_schedSkips = 0u, g_schedBad = 0u;
}

void VU1Interpreter::resetScheduler()
{''')

rep('''    m_flagPipeline = {};
    m_fdiv = {};
    m_efu = {};
    m_storePipeline = {};
    m_vfWritePipeline = {};
    m_viWritePipeline = {};
    m_accWritePipeline = {};
    m_xgkick.active = false;
    m_vfReady = {};
    m_viReady = {};
    m_accReady = {};
    m_vfLatestWrite = {};
    m_viLatestWrite = {};
    m_accLatestWrite = {};
''', '''    // claude-vu1reset: the arrays below only when something may have written them since the last clear.
    const auto snapshot = [this](std::vector<uint8_t> &out)
    {
        out.clear();
        const auto add = [&out](const void *p, size_t n)
        {
            const uint8_t *b = static_cast<const uint8_t *>(p);
            out.insert(out.end(), b, b + n);
        };
        add(&m_flagPipeline, sizeof(m_flagPipeline));
        add(&m_storePipeline, sizeof(m_storePipeline));
        add(&m_vfWritePipeline, sizeof(m_vfWritePipeline));
        add(&m_viWritePipeline, sizeof(m_viWritePipeline));
        add(&m_accWritePipeline, sizeof(m_accWritePipeline));
        add(&m_vfReady, sizeof(m_vfReady));
        add(&m_viReady, sizeof(m_viReady));
        add(&m_accReady, sizeof(m_accReady));
        add(&m_vfLatestWrite, sizeof(m_vfLatestWrite));
        add(&m_viLatestWrite, sizeof(m_viLatestWrite));
        add(&m_accLatestWrite, sizeof(m_accLatestWrite));
    };
    const bool lazy = g_lazyReset != 0 && m_unit == Unit::VU1; // VU1 only (VU0 runs on another thread)
    bool skip = lazy && g_schedClean.load(std::memory_order_relaxed) == this;
    if (skip && g_lazyReset == 2)
    {
        std::vector<uint8_t> now;
        snapshot(now);
        ++g_schedSkips;
        if (now != g_schedSnapshot)
        {
            skip = false;
            if (++g_schedBad <= 20u)
                std::fprintf(stderr, "[vu1-reset] CHECK: arrays changed since the last clear (skip %llu)@@NL@@",
                             static_cast<unsigned long long>(g_schedSkips));
        }
        if ((g_schedSkips & ((1ull << 18) - 1u)) == 0u)
            std::fprintf(stderr, "[vu1-reset] check: %llu clears skipped, %llu arrays found changed@@NL@@",
                         static_cast<unsigned long long>(g_schedSkips), static_cast<unsigned long long>(g_schedBad));
    }
    if (!skip)
    {
        m_flagPipeline = {};
        m_storePipeline = {};
        m_vfWritePipeline = {};
        m_viWritePipeline = {};
        m_accWritePipeline = {};
        m_vfReady = {};
        m_viReady = {};
        m_accReady = {};
        m_vfLatestWrite = {};
        m_viLatestWrite = {};
        m_accLatestWrite = {};
        if (lazy)
        {
            if (g_lazyReset == 2)
                snapshot(g_schedSnapshot);
            g_schedClean.store(this, std::memory_order_relaxed);
        }
    }
    m_fdiv = {};
    m_efu = {};
    m_xgkick.active = false;
''')

rep('''{
    const ScopedCommitGate activeGate(this);
    const auto runStart = std::chrono::steady_clock::now();''', '''{
    const ScopedCommitGate activeGate(this);
    // claude-vu1reset: known clear again only if this run is a translated program that runs to its end.
    const bool schedCleanAtStart = g_lazyReset != 0 && m_unit == Unit::VU1 && g_schedClean.load(std::memory_order_relaxed) == this;
    if (schedCleanAtStart)
        g_schedClean.store(nullptr, std::memory_order_relaxed);
    bool translatedToEnd = false;
    const auto runStart = std::chrono::steady_clock::now();''')

rep('''            if (rc == 0)
            {
                m_cycle = c.cycle;
                m_state.cycles = m_cycle;
                programEnded = true;
                skipInterpreter = true;
            }''', '''            if (rc == 0)
            {
                m_cycle = c.cycle;
                m_state.cycles = m_cycle;
                programEnded = true;
                skipInterpreter = true;
                translatedToEnd = true; // claude-vu1reset
            }''')

rep('''    if (programEnded)
    {
        flushPipelines();
        m_state.ebit = false;
        m_state.haltAfterDelaySlot = false;
        m_pendingHaltD = false;
        m_pendingHaltT = false;
    }''', '''    if (programEnded)
    {
        flushPipelines();
        m_state.ebit = false;
        m_state.haltAfterDelaySlot = false;
        m_pendingHaltD = false;
        m_pendingHaltT = false;
    }
    if (schedCleanAtStart && translatedToEnd && skipInterpreter) // claude-vu1reset
        g_schedClean.store(this, std::memory_order_relaxed);''')

rep('''        !m_stopRequested && vu1aot::g_programCount != 0u)
    {''', '''        !m_stopRequested && vu1aot::g_programCount != 0u &&
        !(g_lazyReset == 2 && (++g_schedForced & 63u) == 0u)) // claude-vu1reset check: every 64th run interpreted
    {''')
rep('''    uint64_t g_schedSkips = 0u, g_schedBad = 0u;''', '''    uint64_t g_schedSkips = 0u, g_schedBad = 0u, g_schedForced = 0u;''')

if '#include <atomic>' not in s:
    s = '#include <atomic>\n' + s
s = s.replace('@@NL@@', chr(92) + 'n')
(here / 'vu_core.cpp').write_text(s, encoding='utf-8')
print('patched')
