# patch_iostep.py (run by patch_iopcalls.py): the instruction that ends an IOP fast batch runs at once.
#
# When iopfast2::runPlain stops at an instruction it leaves to the interpreter (an IO register load or
# store - the sound driver's SPU2 accesses -, an import call, a syscall), fastBatchNew used to return;
# runCpu then ran its servicing pass (nothing is due: the batch limit stops short of every due DMA
# interrupt and guest callback), went round its loop, called fastBatch again - which stopped at the same
# instruction after 0 instructions - and only then called step(). Now fastBatchNew calls step() itself
# when the batch stopped that way inside its limit. Same step(), same state, same order; the empty
# servicing pass's one side effect (scanEpoch, read by the iopscan/iopvoice check modes) is repeated.
# A step() that stops the CPU ends runCpu's loop as before (ioStepStopped).
# PS2X_IOP_IOSTEP: 1 (default) = on, 0 = off (as before), 2 = on plus a check that nothing was due and
# that the fast loop would have stopped at that instruction again.
from pathlib import Path

def patch(s):
    def rep(old, new):
        nonlocal s
        assert s.count(old) == 1, old
        s = s.replace(old, new)

    rep('''        iopfast2::HookBits fast2Hooks{};
        bool fast2HooksReady = false;''', '''        iopfast2::HookBits fast2Hooks{};
        bool fast2HooksReady = false;
        // claude-iopcalls: the instruction that ended a fast batch runs at once (patch_iostep.py).
        static int ioStepRead()
        {
            const char *v = std::getenv("PS2X_IOP_IOSTEP");
            const int mode = v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            std::fprintf(stderr, "[iop-iostep] instruction ending a fast batch %s (PS2X_IOP_IOSTEP=%d)@@NL@@",
                         mode == 0 ? "goes round the loop first (as before)" : mode == 2 ? "steps at once, with check" : "steps at once", mode);
            return mode;
        }
        const int ioStepMode = ioStepRead();
        bool ioStepStopped = false;
        uint64_t ioSteps = 0u, ioStepBad = 0u;
        void ioStepCheck(CpuState &cpu, uint8_t *ram, uint8_t *owned)
        {
            bool bad = memory.hasDmaEvent();
            if (!servicingDmaInterrupts)
                for (const auto &entry : pendingDmaInterrupts)
                    bad = bad || entry.second <= totalCycles;
            if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty())
                bad = bad || pendingGuestCallbacks.begin()->first <= totalCycles;
            // The fast loop again at this pc must stop after 0 instructions (undo anything it did).
            CpuState copy = cpu;
            iopfast2::UndoEntry undo[4];
            size_t undoCount = 0u;
            uint32_t stop = 0u;
            const uint64_t k = iopfast2::runPlain<true>(copy, ram, owned, 1u, iopfast::g_ret == 1, fast2Hooks, stop, undo, &undoCount);
            for (size_t i = undoCount; i-- > 0u;)
            {
                std::memcpy(ram + undo[i].phys, undo[i].ram, 4);
                std::memcpy(owned + undo[i].phys, undo[i].owned, 4);
            }
            bad = bad || k != 0u || stop != iopfast2::StopStep;
            if (bad && ++ioStepBad <= 20u)
                std::fprintf(stderr, "[iop-iostep] CHECK FAILED pc=%08x k=%llu stop=%u@@NL@@", cpu.pc, static_cast<unsigned long long>(k), stop);
            if ((ioSteps & ((1ull << 22) - 1u)) == 0u)
                std::fprintf(stderr, "[iop-iostep] check: %llu instructions stepped at once, %llu failed checks@@NL@@",
                             static_cast<unsigned long long>(ioSteps), static_cast<unsigned long long>(ioStepBad));
        }''')

    rep('''            const bool retFast = iopfast::g_ret == 1;
            uint64_t n = 0, plain = 0;
            while (n < limit)
            {
                uint32_t stop = 0;''', '''            const bool retFast = iopfast::g_ret == 1;
            uint64_t n = 0, plain = 0;
            bool atStep = false; // claude-iopcalls
            while (n < limit)
            {
                uint32_t stop = 0;''')
    rep('''                n += k;
                plain += k;
                if (stop == iopfast2::StopStep)
                    break;''', '''                n += k;
                plain += k;
                if (stop == iopfast2::StopStep)
                {
                    atStep = true; // claude-iopcalls
                    break;
                }''')
    rep('''            totalInstructions += plain;
            totalCycles += plain;
            return n;
        }

        uint64_t fastBatchOld(''', '''            totalInstructions += plain;
            totalCycles += plain;
            if (atStep && ioStepMode != 0 && mode2 == 1 && n < limit) // claude-iopcalls
            {
                // What runCpu did next: its servicing pass (nothing due) and, after n == 0 from the
                // next fastBatch at this pc, step().
                if (n != 0u && !servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    ++scanEpoch;
                ++ioSteps;
                if (ioStepMode == 2)
                    ioStepCheck(cpu, ram, owned);
                if (!step(cpu))
                    ioStepStopped = true;
                return n + 1u;
            }
            return n;
        }

        uint64_t fastBatchOld(''')
    rep('''                    if (ok)
                        ranFast = fastBatch(cpu, limit) != 0u;
                }''', '''                    if (ok)
                        ranFast = fastBatch(cpu, limit) != 0u;
                    if (ioStepStopped) // claude-iopcalls: step() inside the batch stopped the CPU
                    {
                        ioStepStopped = false;
                        break;
                    }
                }''')
    return s.replace('@@NL@@', chr(92) + 'n')

if __name__ == '__main__':
    raise SystemExit('run patch_iopcalls.py')
