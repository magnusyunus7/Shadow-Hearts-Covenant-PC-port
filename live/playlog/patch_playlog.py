# patch_playlog.py: play-logging build (claude-playlog) on claude-vu1reset's vu_core.cpp. Writes vu_core.cpp here.
# 1. PS2X_VU1_KEY_SAMPLE=<base>: every F6 press in the game window records one set of 96 VU1 runs (every
#    37th run, as before) into its own file <base>-<YYYYMMDD-HHMMSS>.bin, and a later F6 starts a new set.
#    Before: only the first F6 counted, and the capture switch turned translated VU1 programs off for the
#    whole run; now only the recorded runs (96 per F6) take the interpreter.
# 2. PS2X_VU1_PROG_STATS=1: the 10 s "[vu1]" report adds the translated programs that used the most VU1
#    time in that window ("[vu1]   program #i entry=.. words=.. key=..: N ms, R runs, U us/run").
# Neither changes what a VU1 program computes.
from pathlib import Path

here = Path(__file__).resolve().parent
s = (here.parent / 'claude-vu1reset' / 'vu_core.cpp').read_text(encoding='utf-8')
assert 'claude-playlog' not in s

def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (s.count(old), old[:80])
    s = s.replace(old, new)

# --- 1. repeatable F6 sessions -------------------------------------------------------------
sub('''        uint32_t busyFrames = 0u;
        bool armed = false;
        bool starting = false;
    };''', '''        uint32_t busyFrames = 0u;
        bool armed = false;
        bool starting = false;
        bool active = false;      // claude-playlog: an F6 set is being recorded
        uint32_t session = 0u;    // claude-playlog: F6 sets started so far
        char sessionPath[1024] = {};
    };

    // claude-playlog: true once per F6 press (key down now, up at the previous poll) in the game window.
    // Test only: PS2X_VU1_SAMPLE_AT_SECONDS=<s1,s2,...> also counts as a press at those seconds after the
    // first poll (for unattended runs, where a script cannot bring the game window to the front).
    bool vu1SampleKeyEdge()
    {
        static const auto testStart = std::chrono::steady_clock::now();
        static std::vector<double> testAt = []
        {
            std::vector<double> v;
            if (const char *e = std::getenv("PS2X_VU1_SAMPLE_AT_SECONDS"))
                for (const char *c = e; *c;)
                {
                    char *end = nullptr;
                    const double x = std::strtod(c, &end);
                    if (end == c)
                        break;
                    v.push_back(x);
                    c = *end == ',' ? end + 1 : end;
                }
            std::sort(v.begin(), v.end(), std::greater<double>());
            return v;
        }();
        if (!testAt.empty() &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - testStart).count() >= testAt.back())
        {
            testAt.pop_back();
            std::fprintf(stderr, "[vu1:sample] test press (PS2X_VU1_SAMPLE_AT_SECONDS)\\n");
            return true;
        }
        static bool wasDown = false;
        unsigned long pid = 0;
        void *front = GetForegroundWindow();
        const bool ours = front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId();
        // 0x8000 = held now, 0x0001 = pressed since the last call (a short tap between two polls)
        const bool down = ours && (GetAsyncKeyState(0x75 /* VK_F6 */) & 0x8001) != 0;
        const bool edge = down && !wasDown;
        wasDown = down;
        return edge;
    }''')

sub('''    bool sampleVu1Program(Vu1Capture &capture)
    {
        if (capture.written >= kVu1SampleLimit || !capture.path)
            return false;
''', '''    bool sampleVu1Program(Vu1Capture &capture)
    {
        if (vu1SampleKeyMode()) // claude-playlog: each F6 press records one set into its own file
        {
            const uint32_t keyFrame = g_ps2xFrameNo;
            if (keyFrame != capture.observedFrame)
            {
                capture.observedFrame = keyFrame;
                if (!capture.active && capture.samplePath && vu1SampleKeyEdge())
                {
                    std::time_t t = std::time(nullptr);
                    std::tm tmv{};
                    localtime_s(&tmv, &t);
                    char stamp[32];
                    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
                    std::snprintf(capture.sessionPath, sizeof(capture.sessionPath), "%s-%s.bin", capture.samplePath, stamp);
                    capture.path = capture.sessionPath;
                    capture.written = 0u;
                    capture.active = true;
                    ++capture.session;
                    std::fprintf(stderr, "[vu1:sample] F6: capture %u starts at frame %u -> %s\\n", capture.session, keyFrame,
                                 capture.sessionPath);
                }
            }
            return capture.active && capture.path && capture.written < kVu1SampleLimit && capture.starting &&
                   g_ps2xStatVu1Runs % kVu1SampleStride == keyFrame % kVu1SampleStride;
        }
        if (capture.written >= kVu1SampleLimit || !capture.path)
            return false;
''')

sub('''        if (!capture.sample || capture.written == 1u || capture.written == kVu1SampleLimit)
            std::fprintf(stderr, "[vu1:%s] capture=%u frame=%u entry=%04x top=%03x itop=%03x gif=%u\\n",
                         label, capture.written, capture.lastFrame, capture.initialState.pc,
                         capture.initialState.top, capture.initialState.itop, bytes);''',
'''        if (!capture.sample || capture.written == 1u || capture.written == kVu1SampleLimit)
            std::fprintf(stderr, "[vu1:%s] capture=%u frame=%u entry=%04x top=%03x itop=%03x gif=%u\\n",
                         label, capture.written, capture.lastFrame, capture.initialState.pc,
                         capture.initialState.top, capture.initialState.itop, bytes);
        if (capture.active && capture.written >= kVu1SampleLimit) // claude-playlog
        {
            capture.active = false;
            std::fprintf(stderr, "[vu1:sample] capture %u done: %u runs in %s (F6 again for another)\\n", capture.session,
                         capture.written, capture.path);
        }''')
# A write failure clears capture.path; in key mode let a later F6 try again with a new file.
sub('''            std::fprintf(stderr, "[vu1:%s] could not open %s\\n", label, capture.path);
            capture.path = nullptr;
            return;''', '''            std::fprintf(stderr, "[vu1:%s] could not open %s\\n", label, capture.path);
            capture.path = nullptr;
            capture.active = false; // claude-playlog
            return;''')
sub('''            std::fprintf(stderr, "[vu1:%s] write failed for %s\\n", label, capture.path);
            capture.path = nullptr;
            return;''', '''            std::fprintf(stderr, "[vu1:%s] write failed for %s\\n", label, capture.path);
            capture.path = nullptr;
            capture.active = false; // claude-playlog
            return;''')

# Only the recorded runs leave translated code in key mode (other capture modes as before).
sub('''    if (aotFresh && isVu1 && fastWrites && trackedCode && !captureEnabled && vu1AotEnabled() &&''',
    '''    if (aotFresh && isVu1 && fastWrites && trackedCode &&
        !(captureEnabled && (!vu1SampleKeyMode() || vu1Capture().armed)) && vu1AotEnabled() && // claude-playlog''')

# --- 2. per-program VU1 time ------------------------------------------------------------------
sub('''        std::map<uint64_t, uint32_t> handoffAt; // (pc << 32 | cycles to budget end) -> count
    };''', '''        std::map<uint64_t, uint32_t> handoffAt; // (pc << 32 | cycles to budget end) -> count
        std::vector<double> progSeconds;  // claude-playlog: per vu1aot::g_programs index
        std::vector<uint64_t> progRuns;
    };
    // claude-playlog: PS2X_VU1_PROG_STATS=1 = per-program VU1 time in the 10 s report.
    const bool g_progStats = []
    {
        const char *v = std::getenv("PS2X_VU1_PROG_STATS");
        const bool on = v && v[0] == '1';
        if (on)
            std::fprintf(stderr, "[vu1] per-program time in the 10 s report: on (PS2X_VU1_PROG_STATS=1)\\n");
        return on;
    }();''')

sub('''    bool skipInterpreter = false;
    bool ranTranslated = false;''', '''    bool skipInterpreter = false;
    bool ranTranslated = false;
    const vu1aot::Program *ranProg = nullptr; // claude-playlog''')
sub('''            ++t_aotStats.aotRuns;
            ranTranslated = true;''', '''            ++t_aotStats.aotRuns;
            ranTranslated = true;
            ranProg = prog; // claude-playlog''')
sub('''        else if (ranTranslated)
            stats.aotSeconds += spent;''', '''        else if (ranTranslated)
        {
            stats.aotSeconds += spent;
            if (g_progStats && ranProg) // claude-playlog
            {
                const size_t i = static_cast<size_t>(ranProg - vu1aot::g_programs);
                if (stats.progSeconds.size() <= i)
                {
                    stats.progSeconds.resize(vu1aot::g_programCount, 0.0);
                    stats.progRuns.resize(vu1aot::g_programCount, 0u);
                }
                if (i < stats.progSeconds.size())
                {
                    stats.progSeconds[i] += spent;
                    ++stats.progRuns[i];
                }
            }
        }''')
sub('''            stats.aotSeconds = stats.resumeSeconds = 0.0;
            stats.missSeconds.clear();''', '''            if (g_progStats && !stats.progSeconds.empty()) // claude-playlog: top programs by time
            {
                std::vector<uint32_t> order;
                for (uint32_t i = 0; i < stats.progSeconds.size(); ++i)
                    if (stats.progRuns[i] != 0u)
                        order.push_back(i);
                std::sort(order.begin(), order.end(),
                          [&](uint32_t a, uint32_t b) { return stats.progSeconds[a] > stats.progSeconds[b]; });
                for (size_t n = 0; n < order.size() && n < 8u; ++n)
                {
                    const uint32_t i = order[n];
                    const vu1aot::Program &p = vu1aot::g_programs[i];
                    std::fprintf(stderr, "[vu1]   program #%u entry=%04x words=%u key=%016llx: %.0fms, %llu runs, %.1fus/run\\n",
                                 i, p.entryPc, p.wordCount, static_cast<unsigned long long>(p.key),
                                 stats.progSeconds[i] * 1000.0, static_cast<unsigned long long>(stats.progRuns[i]),
                                 stats.progSeconds[i] * 1e6 / static_cast<double>(stats.progRuns[i]));
                }
                std::fill(stats.progSeconds.begin(), stats.progSeconds.end(), 0.0);
                std::fill(stats.progRuns.begin(), stats.progRuns.end(), 0u);
            }
            stats.aotSeconds = stats.resumeSeconds = 0.0;
            stats.missSeconds.clear();''')

for inc in ('#include <ctime>', '#include <algorithm>', '#include <vector>', '#include <chrono>', '#include <functional>', '#include <cstdlib>'):
    if inc not in s:
        s = inc + '\n' + s
(here / 'vu_core.cpp').write_text(s, encoding='utf-8')
print('patched', here / 'vu_core.cpp')
