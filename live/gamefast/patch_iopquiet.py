# patch_iopquiet.py: claude-iopaot's IOP emulator with a short path in runEeCycles(), which runs at nearly every guest
# call: no 48 kHz sample due, every IOP thread waiting and the next IOP event later than the new time = only the
# counters move, as the long path would do it. PS2X_IOP_QUIET=0 = always the long path.
import shutil
from pathlib import Path
here = Path(__file__).resolve().parent
src = here / 'iopsrc'
shutil.rmtree(src, ignore_errors=True)
shutil.copytree(here.parent / 'claude-iopaot' / 'src', src)


def edit(path, pairs):
    s = path.read_bytes().decode('utf-8').replace('\r\n', '\n')
    for a, b in pairs:
        assert s.count(a) == 1, (s.count(a), a)
        s = s.replace(a, b)
    path.write_bytes(s.encode('utf-8'))


edit(src / 'emulator' / 'core' / 'iop_spu2.h', [('        void advanceEeCyclesLite(uint64_t eeCycles)\n', '''        // claude-gamefast: as advanceEeCyclesLite() when no sample is due; otherwise changes nothing and returns false.
        bool advanceQuiet(uint64_t eeCycles)
        {
            const uint64_t acc = m_cycleAcc + eeCycles * 48000ull;
            if (m_realtime || acc >= 294912000ull)
                return false;
            m_cycleAcc = acc;
            return true;
        }

        void advanceEeCyclesLite(uint64_t eeCycles)
''')])
edit(src / 'emulator' / 'iop_emulator.h', [('        void runEeCycles(uint64_t eeCycles) noexcept;\n', '''        void runEeCycles(uint64_t eeCycles) noexcept;
        void runEeCyclesLong(uint64_t eeCycles) noexcept; // claude-gamefast
''')])
edit(src / 'emulator' / 'iop_emulator.cpp', [('    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept\n    {\n', '''    // claude-gamefast (patch_iopquiet.py)
    namespace
    {
        int g_iopQuiet = -1;
        __declspec(noinline) void iopQuietSetup()
        {
            const char *v = std::getenv("PS2X_IOP_QUIET");
            g_iopQuiet = !(v && v[0] == '0') && g_hotStaticsOn && hotCache<bool, spu2LiteRead>() && hotCache<uint64_t, iopSyncQuantumRead>() <= 1u &&
                                 hotCache<bool, idleSkipRead>()
                             ? 1
                             : 0;
            std::fprintf(stderr, "[iop-quiet] short path while the IOP waits: %s (PS2X_IOP_QUIET)\\n", g_iopQuiet ? "on" : "off");
        }
    }
    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        Impl &m = *m_impl;
        const uint64_t total = m.eeCycleCarry + eeCycles, target = m.totalCycles + total / 8u;
        const bool poll = g_fioPollUs != 0u && g_fioPollUs != 100u;
        const uint32_t tick = g_fioPollTick + 1u;
        if (g_iopQuiet > 0 && m.idleEpoch == m.stateEpoch && m.totalCycles < m.idleUntil && target <= m.idleUntil &&
            (!poll || (tick & (g_fioPollApplied ? 0xFFFFu : 0x3FFu)) != 0u) && spu2().advanceQuiet(eeCycles))
        {
            if (poll)
                g_fioPollTick = tick;
            m.eeCycleCarry = total % 8u;
            m.totalCycles = target;
            return;
        }
        runEeCyclesLong(eeCycles);
    }

    void IopEmulator::runEeCyclesLong(uint64_t eeCycles) noexcept
    {
        if (g_iopQuiet < 0)
            iopQuietSetup();
''')])
print('patched the IOP emulator')
