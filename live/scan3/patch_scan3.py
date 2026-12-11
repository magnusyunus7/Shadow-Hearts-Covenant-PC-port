# Writes src\: claude-iopcalls' IOP sources where the sound driver's third 128-channel scan loop is
# skipped like the two that claude-iopscan already skips.
#
# User play 2026-12-10 22:30-22:46 (game-thread-bound at 41-51 vblanks/s): IOP instructions per second
# 3-4x the usual, all in sound timer callbacks. A fresh load of the user's save from there shows the
# same: while this area's music plays, SDRV_IOP.IRX's sub 0x8cac4 always has a bit or two set in its
# 128-bit mask, and then tests all 128 bits, one call of the bit test (0x8d2a0) each:
#
#   for (ch = 0; ch < 128; ++ch)              // top 0x8cb08
#       if (bit_test(mask, ch)) sub_8cf24(...);
#
# 41% of all IOP instructions there. Same shape as iopscan's loops, so the same code handles it: every
# instruction of the loop and of the bit test is verified first; registers, instruction count and IOP
# time are left exactly as the skipped iterations leave them (19 instructions each, reads only).
#
# PS2X_IOP_SCAN3=0 = off. PS2X_IOP_SCAN_SKIP=2 = check mode, now for all three loops with every
# register compared. Also: PS2X_IOP_PROF=0 turns off the new "[iop-prof]" log line (which 256-byte
# pieces of IOP code the sound work is in, about every 10 s).
from pathlib import Path
import shutil

here = Path(__file__).resolve().parent
work = here.parent
if not (here / 'src').exists():
    shutil.copytree(work / 'claude-iopcalls' / 'src', here / 'src')
src = (work / 'claude-iopcalls' / 'src' / 'emulator' / 'iop_emulator.cpp').read_text(encoding='utf-8')
assert 'claude-scan3' not in src
NL = chr(92) + 'n'


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''            else if (phys == 0x82E4Cu) { beqWord = 0x10400013u; endOff = 0x60u; bneWord = 0x1460FFE5u; }
            else return 0;''', '''            else if (phys == 0x82E4Cu) { beqWord = 0x10400013u; endOff = 0x60u; bneWord = 0x1460FFE5u; }
            else if (phys == 0x8CB08u && scan3On) { beqWord = 0x10400009u; endOff = 0x38u; bneWord = 0x1460FFEFu; } // claude-scan3
            else return 0;''')
sub('''        // At the top of a scan loop: skip clear channels. Returns instructions accounted (0 = none).
''', '''        // claude-scan3 (patch_scan3.py)
        static bool scan3Read()
        {
            const char *v = std::getenv("PS2X_IOP_SCAN3");
            const bool on = !(v && v[0] == '0');
            std::fprintf(stderr, "[iop-scan3] third sound driver channel scan %s (PS2X_IOP_SCAN3=%d)@@", on ? "skips clear channels" : "runs every channel", on ? 1 : 0);
            return on;
        }
        const bool scan3On = scan3Read();
        struct IopProf
        {
            bool on = [] { const char *v = std::getenv("PS2X_IOP_PROF"); return !(v && v[0] == '0'); }();
            uint32_t calls = 0, samples = 0, random = 1;
            uint32_t bucket[8192] = {}; // 256-byte pieces of IOP RAM
        };
        IopProf iopProf{};
        // One random instruction of the sound work (see fastBatchNew).
        __declspec(noinline) void iopProfAdd(uint32_t pc)
        {
            ++iopProf.bucket[(pc & 0x1FFFFFu) >> 8];
            if (++iopProf.samples < 2048u)
                return;
            char line[320];
            int at = 0;
            for (int k = 0; k < 10; ++k)
            {
                size_t best = 0;
                for (size_t i = 1; i < 8192u; ++i)
                    if (iopProf.bucket[i] > iopProf.bucket[best])
                        best = i;
                at += std::snprintf(line + at, sizeof(line) - static_cast<size_t>(at), " %05x=%.0f%%", static_cast<unsigned>(best << 8),
                                    100.0 * iopProf.bucket[best] / iopProf.samples);
                iopProf.bucket[best] = 0;
            }
            std::fprintf(stderr, "[iop-prof] %.0fM instructions so far; where:%s@@", static_cast<double>(totalInstructions) / 1e6, line);
            std::memset(iopProf.bucket, 0, sizeof(iopProf.bucket));
            iopProf.samples = 0;
        }

        // At the top of a scan loop: skip clear channels. Returns instructions accounted (0 = none).
'''.replace('@@', NL))

# Check mode: predict every register.
sub('''            uint64_t instructions = 0;
            uint64_t epoch = 0;
        };
        uint64_t scanEpoch''', '''            uint64_t instructions = 0;
            uint64_t epoch = 0;
            std::array<uint32_t, 32> gpr{}; // claude-scan3
            uint32_t hi = 0, lo = 0;
            uint32_t loop = 0;
        };
        uint64_t scanCheckedLoop[3] = {}; // claude-scan3
        uint64_t scanEpoch''')
sub('''                if (scanPending.cpu == nullptr)
                    scanPending = {&cpu, newPc, next, now + cost, scanEpoch};
                return 0;''', '''                if (scanPending.cpu == nullptr)
                {
                    scanPending = {&cpu, newPc, next, now + cost, scanEpoch};
                    scanPending.gpr = cpu.gpr; // claude-scan3: as the skip below leaves them
                    scanPending.gpr[16] = next;
                    scanPending.gpr[2] = 0u;
                    scanPending.gpr[3] = next < 128u ? 1u : 0u;
                    scanPending.gpr[4] = (next - 1u) & 31u;
                    scanPending.gpr[5] = next - 1u;
                    scanPending.gpr[31] = cpu.pc + 16u;
                    scanPending.hi = cpu.hi;
                    scanPending.lo = cpu.lo;
                    scanPending.loop = phys == 0x8CB08u ? 2u : phys == 0x82F14u ? 1u : 0u;
                }
                return 0;''')
sub('''            const bool ok = cpu.gpr[16] == scanPending.s0 && now == scanPending.instructions;
            ++scanChecked;''', '''            const bool ok = cpu.gpr == scanPending.gpr && cpu.hi == scanPending.hi && cpu.lo == scanPending.lo &&
                            !cpu.branchPending && !cpu.pendingLoad && now == scanPending.instructions; // claude-scan3: all registers
            ++scanCheckedLoop[scanPending.loop];
            ++scanChecked;''')
sub('''                std::fprintf(stderr, "[iop-scan] check %llu predictions, %llu mismatches@@",
                             static_cast<unsigned long long>(scanChecked), static_cast<unsigned long long>(scanBad));'''.replace('@@', NL),
    '''                std::fprintf(stderr, "[iop-scan] check %llu predictions, %llu mismatches (loops %llu/%llu/%llu)@@",
                             static_cast<unsigned long long>(scanChecked), static_cast<unsigned long long>(scanBad),
                             static_cast<unsigned long long>(scanCheckedLoop[0]), static_cast<unsigned long long>(scanCheckedLoop[1]),
                             static_cast<unsigned long long>(scanCheckedLoop[2]));'''.replace('@@', NL))

# The live loop.
sub('''                    fast2Hooks.set(h);
                fast2HooksReady = true;''', '''                    fast2Hooks.set(h);
                if (scan3On) // claude-scan3
                    fast2Hooks.set(0x8CB08u);
                fast2HooksReady = true;''')
sub('''                const uint64_t skipped = (phys == 0x82E4Cu || phys == 0x82F14u)''',
    '''                const uint64_t skipped = (phys == 0x82E4Cu || phys == 0x82F14u || phys == 0x8CB08u)''')
# iop-prof: every 8th batch first runs up to a random count of 1..4096 instructions (stopping early and
# going on changes nothing); if it gets that far, the instruction it stopped at is the sample.
sub('''                const uint64_t k = mode2 == 2 ? fast2Check(cpu, ram, owned, limit - n, retFast, stop)
                                              : iopfast2::runPlain<false>(cpu, ram, owned, limit - n, retFast, fast2Hooks, stop);
                n += k;
                plain += k;''', '''                uint64_t cap = limit - n;
                bool sample = false;
                if (iopProf.on && (++iopProf.calls & 7u) == 0u) // claude-scan3
                {
                    iopProf.random = iopProf.random * 1664525u + 1013904223u;
                    const uint64_t r = (iopProf.random >> 20) + 1u;
                    sample = r < cap;
                    cap = sample ? r : cap;
                }
                const uint64_t k = mode2 == 2 ? fast2Check(cpu, ram, owned, cap, retFast, stop)
                                              : iopfast2::runPlain<false>(cpu, ram, owned, cap, retFast, fast2Hooks, stop);
                n += k;
                plain += k;
                if (sample && stop == iopfast2::StopLimit && k == cap)
                    iopProfAdd(cpu.pc);''')
# The old loop (check modes run it).
sub('''                if ((phys & 0xFFFFFF00u) == 0x82E00u || (phys & 0xFFFFFF00u) == 0x82F00u)''',
    '''                if ((phys & 0xFFFFFF00u) == 0x82E00u || (phys & 0xFFFFFF00u) == 0x82F00u || (phys & 0xFFFFFF00u) == 0x8CB00u)''')
(here / 'src' / 'emulator' / 'iop_emulator.cpp').write_text(src, encoding='utf-8')
print('patched')
