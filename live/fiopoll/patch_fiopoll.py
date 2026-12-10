# patch_fiopoll.py: slower file-module command poll (claude-fiopoll). Copies claude-spu2batch's IOP
# sources to src/ and patches iop_emulator.cpp.
#
# The game's file I/O module on the IOP (FIOIRX, "File I/O Library Ver 2.06") has a thread that waits
# for commands from its RPC handlers: it arms a 100 us alarm (USec2SysClock, SetAlarm), sleeps, is woken
# by the alarm handler (iWakeupThread) and looks at its command word; 99.9% of the wakes find nothing.
# That is about 10,000 wakes per emulated second: a quarter of all IOP instructions in the field, four
# import calls, an alarm and two thread switches each, about 8% of the game thread.
#
# The period is the immediate of `addiu v1, zero, 100` at 0x46190, which the loop stores as its next
# delay (0x58604). PS2X_IOP_FIO_POLL_US (default 1000) rewrites that immediate in IOP RAM when the
# module's code is found there (four words compared). The module itself sets the delay to 0 while a
# command is in progress, so reads run back to back as before; only the pickup of a new command waits up
# to 1 ms instead of 0.1 ms. Its watchdog (a 10 ms alarm counter, fires after 15 s without a poll) is
# not affected. Not exact: IOP timing changes. PS2X_IOP_FIO_POLL_US=0: the game's 100 us.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
src = here / 'src'
if src.exists():
    shutil.rmtree(src)
shutil.copytree(work / 'claude-spu2batch' / 'src', src)
e = src / 'emulator' / 'iop_emulator.cpp'
s = e.read_text(encoding='utf-8')
assert 'claude-fiopoll' not in s

old = '''    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
'''
assert s.count(old) == 1
s = s.replace(old, '''    // claude-fiopoll: see patch_fiopoll.py.
    namespace
    {
        uint32_t fioPollRead()
        {
            const char *e = std::getenv("PS2X_IOP_FIO_POLL_US");
            uint32_t us = e && *e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 10)) : 1000u;
            if (us != 0u)
                us = std::clamp<uint32_t>(us, 100u, 30000u);
            std::fprintf(stderr, "[fio-poll] file module command poll: %s (PS2X_IOP_FIO_POLL_US=%u)@@NL@@",
                         us == 0u || us == 100u ? "the game's 100 us" : "slower", us);
            return us;
        }
        const uint32_t g_fioPollUs = fioPollRead();
        uint32_t g_fioPollTick = 0u;
        bool g_fioPollApplied = false;
        void fioPollCheck(uint8_t *ram)
        {
            // Look every 1024 calls until applied, then every 65536 (a reloaded module is patched again).
            const uint32_t mask = g_fioPollApplied ? 0xFFFFu : 0x3FFu;
            if ((++g_fioPollTick & mask) != 0u)
                return;
            uint32_t w[4];
            std::memcpy(w, ram + 0x4618Cu, 16);
            const uint32_t want = 0x24030000u | g_fioPollUs;
            if (w[0] != 0x2410FFFFu || w[2] != 0x3C010005u || w[3] != 0xAC238604u)
                return;
            if (w[1] == 0x24030064u)
            {
                std::memcpy(ram + 0x46190u, &want, 4);
                if (!g_fioPollApplied)
                    std::fprintf(stderr, "[fio-poll] file module found, command poll 100 -> %u us@@NL@@", g_fioPollUs);
                g_fioPollApplied = true;
            }
        }
    }

    void IopEmulator::runEeCycles(uint64_t eeCycles) noexcept
    {
        if (g_fioPollUs != 0u && g_fioPollUs != 100u) // claude-fiopoll
            fioPollCheck(m_impl->memory.fastRamData());
''')
s = s.replace('@@NL@@', chr(92) + 'n')
e.write_text(s, encoding='utf-8')
print('patched')
