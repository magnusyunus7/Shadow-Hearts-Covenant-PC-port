# Writes src\: claude-scan3's IOP sources where the fast path runs the sound driver's translated code
# (iop_aot.h, iop_gen.py) instead of interpreting it.
#
# PS2X_IOP_AOT=0 = interpret as before. PS2X_IOP_AOT=3 = alternate every 65536 batches and print the time per
# instruction of both. Check: PS2X_IOP_FAST2=2 (with AOT on) runs every batch in the translated code and
# again in the oldest interpreter loop and compares registers, RAM and the instruction count.
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
if not (here / 'src').exists():
    shutil.copytree(work / 'claude-scan3' / 'src', here / 'src')
src = (work / 'claude-scan3' / 'src' / 'emulator' / 'iop_emulator.cpp').read_text(encoding='utf-8')
assert 'claude-iopaot' not in src
for f in ('iop_aot.h', 'iop_aot_rt.h'):
    shutil.copyfile(here / f, here / 'src' / 'emulator' / f)
NL = chr(92) + 'n'


def sub(old, new):
    global src
    assert src.count(old) == 1, (old[:80], src.count(old))
    src = src.replace(old, new.replace('@@', NL))


sub('#include "iop_run2.h" // claude-iopfast2\n', '#include "iop_run2.h" // claude-iopfast2\n#include "iop_aot.h" // claude-iopaot\n')
sub('''        uint64_t fastBatchNew(CpuState &cpu, uint64_t limit, int mode2)
        {''', '''        // claude-iopaot (patch_iopaot.py)
        static int aotRead()
        {
            const char *v = std::getenv("PS2X_IOP_AOT");
            const int m = v && (v[0] == '0' || v[0] == '3') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-aot] sound driver code %s (%u pieces; PS2X_IOP_AOT=%d)@@",
                         m == 0 ? "interpreted" : m == 3 ? "translated and interpreted in turn, timed" : "translated ahead of time", iopaot::kEntryCount, m);
            return m;
        }
        const int aotMode = aotRead();
        uint64_t aotCalls = 0, aotCycles[2] = {}, aotCount[2] = {};
        __declspec(noinline) uint64_t aotTimed(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, uint32_t &stop)
        {
            const int old = static_cast<int>((aotCalls++ >> 16) & 1u);
            const uint64_t t0 = __rdtsc();
            const uint64_t n = old ? iopfast2::runPlain<false>(cpu, ram, owned, limit, true, fast2Hooks, stop)
                                   : iopaot::run<false>(cpu, ram, owned, limit, fast2Hooks, stop);
            aotCycles[old] += __rdtsc() - t0;
            aotCount[old] += n;
            if ((aotCalls & ((1ull << 21) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-aot] time: translated %.1f, interpreted %.1f TSC ticks per instruction (%llu / %llu); translated runs: %.1f%% of instructions in translated code@@",
                             static_cast<double>(aotCycles[0]) / static_cast<double>(aotCount[0]), static_cast<double>(aotCycles[1]) / static_cast<double>(aotCount[1]),
                             static_cast<unsigned long long>(aotCount[0]), static_cast<unsigned long long>(aotCount[1]),
                             100.0 * static_cast<double>(iopaot::g_inCode) / static_cast<double>(iopaot::g_inCode + iopaot::g_inInterpreter));
            return n;
        }

        uint64_t fastBatchNew(CpuState &cpu, uint64_t limit, int mode2)
        {''')
sub('''                    fast2Hooks.set(0x8CB08u);
                fast2HooksReady = true;''', '''                    fast2Hooks.set(0x8CB08u);
                iopaot::init(fast2Hooks); // claude-iopaot
                fast2HooksReady = true;''')
sub('''                                              : iopfast2::runPlain<false>(cpu, ram, owned, cap, retFast, fast2Hooks, stop);''',
    '''                               : aotMode == 1 && retFast ? iopaot::run<false>(cpu, ram, owned, cap, fast2Hooks, stop) // claude-iopaot
                               : aotMode == 3 && retFast ? aotTimed(cpu, ram, owned, cap, stop)
                                              : iopfast2::runPlain<false>(cpu, ram, owned, cap, retFast, fast2Hooks, stop);''')
sub('''            const uint64_t kNew = iopfast2::runPlain<true>(cpu, ram, owned, limit, retFast, fast2Hooks, stopNew,
                                                           fast2Undo.data(), &undoCount);''',
    '''            const uint64_t kNew = aotMode != 0 && retFast
                                      ? iopaot::run<true>(cpu, ram, owned, limit, fast2Hooks, stopNew, fast2Undo.data(), &undoCount) // claude-iopaot
                                      : iopfast2::runPlain<true>(cpu, ram, owned, limit, retFast, fast2Hooks, stopNew,
                                                           fast2Undo.data(), &undoCount);''')
sub('''                std::fprintf(stderr, "[iop-fast2] check %llu batches, %llu instructions, %llu mismatches@@",'''.replace('@@', NL),
    '''                std::fprintf(stderr, "[iop-fast2] check (%.1f%% in translated code) %llu batches, %llu instructions, %llu mismatches@@",
                             100.0 * static_cast<double>(iopaot::g_inCode) / static_cast<double>(iopaot::g_inCode + iopaot::g_inInterpreter + 1u), // claude-iopaot''')
(here / 'src' / 'emulator' / 'iop_emulator.cpp').write_text(src, encoding='utf-8')
print('patched')
