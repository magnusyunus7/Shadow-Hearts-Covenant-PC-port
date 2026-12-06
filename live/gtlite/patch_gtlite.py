# claude-gtlite: two small game-thread savings on top of the iopfast build.
#  1. SPU2 clock (PS2X_SPU2_LOCK_SKIP=0 = off): IopEmulator::runEeCycles runs at every EE checkpoint
#     (a few dozen EE cycles) and took the SPU2 mutex each time, shared with the audio thread, to add
#     the cycles to the 48 kHz accumulator. A frame is only due every 6144 EE cycles; the accumulator
#     is only touched on the game thread, so the mutex is now taken only when a frame is due (then
#     the old advanceEeCycles runs). Same frames at the same points.
#  2. Live probe (PS2X_PROBE_STAT_MS, default 250; 0 = every check as before): probe.txt's
#     timestamp was read (a file system call) at every guest frame; now at most every 250 ms of
#     host time. Rules, pokes and "every" output per frame are unchanged; an edited probe.txt is
#     picked up within a quarter second.
# Writes src\ (claude-iopfast\src + patch 1) and ps2_runtime_fusion.cpp + live_probe.h
# (claude-spellstall's, + patch 2).
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
srcdir = here / 'src'
if srcdir.exists():
    shutil.rmtree(srcdir)
shutil.copytree(work / 'claude-iopfast' / 'src', srcdir)
shutil.copyfile(work / 'claude-spellstall' / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')

s = ''


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:80], s.count(old))
    s = s.replace(old, new)


p = srcdir / 'emulator' / 'core' / 'iop_spu2.h'
s = p.read_text(encoding='utf-8')
sub('''        void advanceEeCycles(uint64_t eeCycles)
        {''', '''        // claude-gtlite: advanceEeCycles without the mutex while no 48 kHz frame is due. The
        // accumulator is only used on the game thread (here and in reset()).
        void advanceEeCyclesLite(uint64_t eeCycles)
        {
            constexpr uint64_t kEeClock = 294912000ull;
            if (m_realtime)
                return;
            const uint64_t acc = m_cycleAcc + eeCycles * 48000ull;
            if (acc < kEeClock)
            {
                m_cycleAcc = acc;
                return;
            }
            advanceEeCycles(eeCycles);
        }

        void advanceEeCycles(uint64_t eeCycles)
        {''')
p.write_text(s, encoding='utf-8')

p = srcdir / 'emulator' / 'iop_emulator.cpp'
s = p.read_text(encoding='utf-8')
sub('''        spu2().advanceEeCycles(eeCycles); // SPU2 audio follows emulated time''',
    '''        // claude-gtlite: PS2X_SPU2_LOCK_SKIP=0 = always take the SPU2 mutex (old).
        static const bool spu2Lite = []
        {
            const char *v = std::getenv("PS2X_SPU2_LOCK_SKIP");
            return !(v && v[0] == '0');
        }();
        if (spu2Lite)
            spu2().advanceEeCyclesLite(eeCycles); // SPU2 audio follows emulated time
        else
            spu2().advanceEeCycles(eeCycles);''')
p.write_text(s, encoding='utf-8')

p = here / 'live_probe.h'
s = (work / 'claude-spellstall' / 'live_probe.h').read_text(encoding='utf-8')
sub('''    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(filePath(), ec);
    bool loaded = false;
    if (!ec && stamp != g_stamp)
    {
        g_stamp = stamp;
        load();
        loaded = true;
    }''', '''    // claude-gtlite: read probe.txt's timestamp at most every PS2X_PROBE_STAT_MS (default 250) ms.
    static const int64_t statMs = []
    {
        const char *v = std::getenv("PS2X_PROBE_STAT_MS");
        return static_cast<int64_t>(v && *v ? std::atoll(v) : 250);
    }();
    static int64_t lastStatMs = INT64_MIN / 2;
    bool loaded = false;
    if (statMs <= 0 || g_lastCheckMs - lastStatMs >= statMs)
    {
        lastStatMs = g_lastCheckMs;
        std::error_code ec;
        const auto stamp = std::filesystem::last_write_time(filePath(), ec);
        if (!ec && stamp != g_stamp)
        {
            g_stamp = stamp;
            load();
            loaded = true;
        }
    }''')
if '#include <climits>' not in s and '#include <cstdint>' in s:
    s = s.replace('#include <cstdint>', '#include <cstdint>\n#include <climits>', 1)
p.write_text(s, encoding='utf-8')
print('patched')
