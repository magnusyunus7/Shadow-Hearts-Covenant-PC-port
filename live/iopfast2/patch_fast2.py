# patch_fast2.py: the IOP fast path runs its batches with iop_run2.h's loop (claude-iopfast2). Patches
# this folder's src/emulator/iop_emulator.cpp (a copy of claude-iopvoice's patched IOP sources) and
# copies iop_run2.h next to it.
#
# The old fastBatch calls iopfast::exec once per instruction. exec reads and writes the CPU's pc,
# branch and load delay state in the CpuState struct each time, and the loop around it tests the
# pending-interrupt condition and the iopscan / iopvoice hook addresses before every instruction.
# iopfast2::runPlain does the same instruction work with that state in locals for the whole batch,
# and stops at the hook addresses through a bit per RAM word. Offline (claude-iopwarm) it is about
# 1.4-1.6x faster per instruction on the sound driver's voice loop, and it matched the old loop on
# 40,000 random programs and states (2.7 million instructions).
#
# The interrupt test moves to the batch start. It cannot change inside a batch: the IOP interrupt
# status is only ever cleared (by IO register writes, which go to step()), and its mask and enable
# only change in intrman imports (also step()); runPlain never writes COP0.
#
# PS2X_IOP_FAST2=3: timing: old and new loop alternate every 65536 batches in one run; TSC ticks per
# IOP instruction for each ("[iop-fast2] time"), so both see the same scenes and machine load.
#
# PS2X_IOP_FAST2=0: the old loop. =2: check mode: each batch (at most 4096 instructions) runs with an
# undo log of stored words, is rewound, runs again in the old loop, and the two are compared (CPU
# state, instruction count, stop reason, every stored word); the old loop's result is kept. The old
# loop is also used whenever another IOP check mode is on (PS2X_IOP_FAST_CHECK, PS2X_IOP_FAST_RET=2,
# PS2X_IOP_SCAN_SKIP=2, PS2X_IOP_VOICE_SKIP=2).
import shutil
from pathlib import Path

here = Path(__file__).resolve().parent
f = here / 'src' / 'emulator' / 'iop_emulator.cpp'
shutil.copyfile(here / 'iop_run2.h', f.parent / 'iop_run2.h')
s = f.read_text(encoding='utf-8')
assert 'claude-iopfast2' not in s and 'claude-iopvoice' in s


def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:70], s.count(old))
    s = s.replace(old, new)


s = '#include "iop_run2.h" // claude-iopfast2\n' + s

sub('''        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {
            uint8_t *const ram = memory.fastRamData();''', '''        // claude-iopfast2: see patch_fast2.py.
        static int fast2Mode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_FAST2");
                int m = !v || !v[0] ? 1 : (v[0] == '2' ? 2 : (v[0] == '3' ? 3 : (v[0] == '0' ? 0 : 1)));
                const bool otherCheck = iopfast::g_check || iopfast::g_ret == 2 || scanMode() == 2 || voiceMode() == 2;
                if (otherCheck && m != 0)
                    m = 0;
                std::fprintf(stderr, "[iop-fast2] IOP fast path batches %s (PS2X_IOP_FAST2=%d%s)\\n",
                             m == 0 ? "in the old loop" : (m == 2 ? "in both loops, compared" : (m == 3 ? "alternating old and new loop, timed" : "with the CPU state in locals")), m,
                             otherCheck ? ", old loop while another IOP check mode is on" : "");
                return m;
            }();
            return mode;
        }
        iopfast2::HookBits fast2Hooks{};
        bool fast2HooksReady = false;
        std::vector<iopfast2::UndoEntry> fast2Undo;
        uint64_t fast2Batches = 0, fast2Instructions = 0, fast2Bad = 0;

        // The old loop without its hooks: stops where runPlain stops.
        uint64_t fast2Old(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast, uint32_t &stop)
        {
            uint64_t n = 0;
            stop = iopfast2::StopLimit;
            while (n < limit)
            {
                const uint32_t pc = cpu.pc;
                if (pc == kThreadReturnSentinel || pc == kCallReturnSentinel)
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                const uint32_t phys = pc & 0x1FFFFFFFu;
                if (phys >= kRamSize || (phys & 3u) != 0u)
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                if (fast2Hooks.test(phys))
                {
                    stop = iopfast2::StopHook;
                    break;
                }
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u)
                    {
                        stop = iopfast2::StopStep;
                        break;
                    }
                }
                if (!iopfast::exec(cpu, instruction, ram, owned))
                {
                    stop = iopfast2::StopStep;
                    break;
                }
                ++n;
            }
            return n;
        }

        // Check mode: runPlain with an undo log, rewind, the old loop, compare; keeps the old result.
        uint64_t fast2Check(CpuState &cpu, uint8_t *ram, uint8_t *owned, uint64_t limit, bool retFast, uint32_t &stop)
        {
            limit = std::min<uint64_t>(limit, 4096u);
            if (fast2Undo.size() < 4096u)
                fast2Undo.resize(4096u);
            const CpuState before = cpu;
            size_t undoCount = 0;
            uint32_t stopNew = 0;
            const uint64_t kNew = iopfast2::runPlain<true>(cpu, ram, owned, limit, retFast, fast2Hooks, stopNew,
                                                           fast2Undo.data(), &undoCount);
            const CpuState fast = cpu;
            std::vector<std::array<uint8_t, 8>> after(undoCount);
            for (size_t i = 0; i < undoCount; ++i)
            {
                std::memcpy(after[i].data(), ram + fast2Undo[i].phys, 4);
                std::memcpy(after[i].data() + 4, owned + fast2Undo[i].phys, 4);
            }
            for (size_t i = undoCount; i-- > 0;)
            {
                std::memcpy(ram + fast2Undo[i].phys, fast2Undo[i].ram, 4);
                std::memcpy(owned + fast2Undo[i].phys, fast2Undo[i].owned, 4);
            }
            cpu = before;
            const uint64_t kOld = fast2Old(cpu, ram, owned, limit, retFast, stop);
            bool same = kOld == kNew && stop == stopNew && iopfast::sameState(cpu, fast);
            for (size_t i = 0; same && i < undoCount; ++i)
                same = std::memcmp(after[i].data(), ram + fast2Undo[i].phys, 4) == 0 &&
                       std::memcmp(after[i].data() + 4, owned + fast2Undo[i].phys, 4) == 0;
            ++fast2Batches;
            fast2Instructions += kOld;
            if (!same && ++fast2Bad <= 20u)
            {
                std::fprintf(stderr, "[iop-fast2] check MISMATCH start pc=%08x: old %llu instr stop %u pc %08x, new %llu instr stop %u pc %08x\\n",
                             before.pc, static_cast<unsigned long long>(kOld), stop, cpu.pc,
                             static_cast<unsigned long long>(kNew), stopNew, fast.pc);
                for (int r = 0; r < 32; ++r)
                    if (cpu.gpr[r] != fast.gpr[r])
                        std::fprintf(stderr, "[iop-fast2]   r%d old=%08x new=%08x\\n", r, cpu.gpr[r], fast.gpr[r]);
            }
            if ((fast2Batches & ((1ull << 18) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-fast2] check %llu batches, %llu instructions, %llu mismatches\\n",
                             static_cast<unsigned long long>(fast2Batches), static_cast<unsigned long long>(fast2Instructions),
                             static_cast<unsigned long long>(fast2Bad));
            return kOld;
        }

        // Timing mode (3): old and new loop alternate every 65536 batches; CPU cycles per instruction each.
        uint64_t fast2TimeBatches = 0, fast2Cycles[2] = {}, fast2Count[2] = {};
        const int fast2ModeCached = fast2Mode(); // read once: a function-local static costs a TLS check per call
        uint64_t fastBatch(CpuState &cpu, uint64_t limit)
        {
            const int mode2 = fast2ModeCached;
            if (mode2 == 0)
                return fastBatchOld(cpu, limit);
            if (mode2 == 3)
            {
                const int old = static_cast<int>((fast2TimeBatches++ >> 16) & 1u);
                const uint64_t t0 = __rdtsc();
                const uint64_t n = old ? fastBatchOld(cpu, limit) : fastBatchNew(cpu, limit, 1);
                fast2Cycles[old] += __rdtsc() - t0;
                fast2Count[old] += n;
                if ((fast2TimeBatches & ((1ull << 21) - 1u)) == 0u && fast2Count[0] != 0u && fast2Count[1] != 0u)
                {
                    const double c0 = static_cast<double>(fast2Cycles[0]) / static_cast<double>(fast2Count[0]);
                    const double c1 = static_cast<double>(fast2Cycles[1]) / static_cast<double>(fast2Count[1]);
                    std::fprintf(stderr, "[iop-fast2] time: new %.1f, old %.1f TSC ticks per IOP instruction (%.2fx; %llu / %llu instructions)\\n",
                                 c0, c1, c1 / c0,
                                 static_cast<unsigned long long>(fast2Count[0]), static_cast<unsigned long long>(fast2Count[1]));
                }
                return n;
            }
            return fastBatchNew(cpu, limit, mode2);
        }

        uint64_t fastBatchNew(CpuState &cpu, uint64_t limit, int mode2)
        {
            uint8_t *const ram = memory.fastRamData();
            uint8_t *const owned = memory.fastOwnedData();
            if (!fast2HooksReady)
            {
                // Every pc where scanSkip or voiceSkip can act (both return 0 anywhere else).
                for (const uint32_t h : {0x82E4Cu, 0x82F14u, 0x81880u, 0x818F8u, 0x81970u, 0x819B8u, 0x81A00u, 0x81A94u,
                                         0x8A624u, 0x8A9B8u})
                    fast2Hooks.set(h);
                fast2HooksReady = true;
            }
            const uint32_t status = cpu.cop0[12];
            if ((status & 3u) == 1u && memory.interruptControl() != 0u &&
                (memory.interruptStatus() & memory.interruptMask()) != 0u)
                return 0;
            const bool retFast = iopfast::g_ret == 1;
            uint64_t n = 0, plain = 0;
            while (n < limit)
            {
                uint32_t stop = 0;
                const uint64_t k = mode2 == 2 ? fast2Check(cpu, ram, owned, limit - n, retFast, stop)
                                              : iopfast2::runPlain<false>(cpu, ram, owned, limit - n, retFast, fast2Hooks, stop);
                n += k;
                plain += k;
                if (stop == iopfast2::StopStep)
                    break;
                if (stop != iopfast2::StopHook || n >= limit)
                    continue; // StopLimit in check mode (4096 cap) or the budget is used up: the loop test decides
                // At a hook pc, exactly as the old loop: the skips first, else this one instruction.
                const uint32_t phys = cpu.pc & 0x1FFFFFFFu;
                const uint64_t skipped = (phys == 0x82E4Cu || phys == 0x82F14u)
                                             ? scanSkip(cpu, ram, phys, limit - n, totalInstructions + plain)
                                             : voiceSkip(cpu, ram, phys, limit - n, totalInstructions + plain);
                if (skipped != 0u)
                {
                    totalInstructions += skipped;
                    totalCycles += skipped;
                    n += skipped;
                    continue;
                }
                uint32_t instruction;
                std::memcpy(&instruction, ram + phys, 4);
                if (instruction == 0x03E00008u)
                {
                    uint32_t delay = 0x24000000u;
                    if (phys + 8u <= kRamSize)
                        std::memcpy(&delay, ram + phys + 4u, 4);
                    if (!retFast || (delay & 0xFFFF0000u) == 0x24000000u)
                        break;
                }
                if (!iopfast::exec(cpu, instruction, ram, owned))
                    break;
                ++n;
                ++plain;
            }
            totalInstructions += plain;
            totalCycles += plain;
            return n;
        }

        uint64_t fastBatchOld(CpuState &cpu, uint64_t limit)
        {
            uint8_t *const ram = memory.fastRamData();''')

sub('''        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)''',
    '''        static_assert(kRamSize == 2u * 1024u * 1024u, "iop_run2.h assumes 2 MB of IOP RAM"); // claude-iopfast2

        uint32_t runCpu(CpuState &cpu, uint32_t instructionBudget)''')

for inc in ('<algorithm>', '<array>', '<vector>', '<initializer_list>', '<intrin.h>'):
    s = '#include ' + inc + '\n' + s
f.write_text(s, encoding='utf-8')
print('patched', f)
