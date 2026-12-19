# claude-irqgate: claude-gamefast/iopsrc with "interrupts off" honoured on the IOP, and handlers that do not interrupt each other.
#
# Why: the picture could stop for good while the music went on, at a change of music. The sound driver keeps "an upload to the
# sound chip is running" in a byte it shares with other flags (0x902c8). When it starts a piece of music it changes another
# flag in that byte with interrupts off (0x8bea8-0x8bec8, 0x8e120-0x8e140). CpuSuspendIntr only set a flag here, so the
# upload-finished interrupt (irq 0x28) could come between the read and the write: its handler cleared "running", the old value
# was written back, and the next upload was queued but never started. The game waits for that upload without a time limit.
#
# Fix: what is due waits while a thread that can run has interrupts off, or while a handler runs (timer, completion callback,
# command from the EE); at most kGateCycles (about 5 ms of IOP time) per stretch, so a flag left off cannot stop the IOP.
# PS2X_IOP_IRQ_GATE=0 = as before, 2 = only the interrupts-off stretches. "[iop-gate]" counts what came due in such a stretch.
# PS2X_DMA_WORST (build.py aim) = test program that puts the upload-finished interrupt right there. PS2X_IRQ_WORST (build.py
# worst) = an earlier one that aims the sound timer and disc callbacks at protected code; it never froze.
from pathlib import Path
import shutil
here = Path(__file__).resolve().parent
src = here / 'iopsrc'
shutil.rmtree(src); shutil.copytree(here.parent / 'claude-gamefast' / 'iopsrc', src)

def patch(rel, subs):
    p = src / rel; t = p.read_bytes().decode('utf-8'); crlf = '\r\n' in t; t = t.replace('\r\n', '\n')
    for a, b in subs:
        assert t.count(a) == 1, (rel, t.count(a), a)
        t = t.replace(a, b)
    p.write_bytes((t.replace('\n', '\r\n') if crlf else t).encode('utf-8'))

patch('emulator/core/iop_kernel.h', [('        [[nodiscard]] IopThread *beginNextReady(uint64_t currentCycle);\n',
'''        [[nodiscard]] IopThread *beginNextReady(uint64_t currentCycle);
        // claude-irqgate: go on with thread `id` (interrupts off) whatever else is ready; nullptr if it cannot run.
        [[nodiscard]] IopThread *beginSame(int id)
        {
            const auto it = m_threads.find(id);
            if (it == m_threads.end() || it->second.state != IopThreadState::Ready)
                return nullptr;
            m_currentThread = &it->second;
            it->second.state = IopThreadState::Running;
            it->second.cpu.stopped = false;
            it->second.cpu.yielded = false;
            return m_currentThread;
        }
''')])

patch('emulator/iop_emulator.cpp', [
('        void servicePendingDmaInterrupts()\n        {\n',
'''        // claude-irqgate: true = something is due but the running thread has interrupts off, so it waits.
        // Only called with something due. kind: 0 DMA end, 1 callback, 2 timer, 3 other thread.
        // Also true inside a handler (timer, completion callback, command from the EE): on a PS2 handlers do not interrupt each
        // other. PS2X_IOP_IRQ_GATE=2 = only the stretches with interrupts off.
        static int gateMode()
        {
            static const int mode = []
            {
                const char *v = std::getenv("PS2X_IOP_IRQ_GATE");
                return v && (v[0] == '0' || v[0] == '2') ? v[0] - '0' : 1;
            }();
            return mode;
        }
        bool interruptsOff() const { return memory.interruptControl() == 0u || (handlerDepth != 0u && gateMode() == 1); }
        struct HandlerScope
        {
            uint32_t &depth;
            explicit HandlerScope(uint32_t &d) : depth(d) { ++depth; }
            ~HandlerScope() { --depth; }
        };
        uint32_t handlerDepth = 0u;
        bool gateHolds(int kind, uint32_t pc, uint32_t what)
        {
            if (!interruptsOff() || (gateIgnore && handlerDepth == 0u))
            {
                gateSince = ~0ull;
                return false;
            }
            static const bool on = []
            {
                const bool r = gateMode() != 0;
                std::fprintf(stderr, "[iop-gate] interrupts-off stretches on the IOP: %s (PS2X_IOP_IRQ_GATE)\\n", gateMode() == 1 ? "kept whole, and handlers" : r ? "kept whole" : "cut into (old)");
                return r;
            }();
            if (gateSince == ~0ull)
            {
                gateSince = totalCycles;
                gateSeen = 0;
            }
            if ((gateSeen & (1u << kind)) == 0u) // each kind once per stretch; kind 3 = a slice ended inside one
            {
                gateSeen |= 1u << kind;
                ++gateHits[kind];
                const uint64_t all = gateHits[kind];
                if ((kind < 3 && (all <= 12u || (all & (all - 1u)) == 0u)) || totalCycles - gateReport > 1100000000ull) // ~30 s
                {
                    gateReport = totalCycles;
                    std::fprintf(stderr, "[iop-gate] due with interrupts off: kind %d pc=%05x what=%05x; so far dma %llu callback %llu timer %llu thread %llu, let in after the limit %llu\\n",
                                 kind, pc, what, static_cast<unsigned long long>(gateHits[0]), static_cast<unsigned long long>(gateHits[1]),
                                 static_cast<unsigned long long>(gateHits[2]), static_cast<unsigned long long>(gateHits[3]), static_cast<unsigned long long>(gateLate));
                }
            }
            if (!on)
                return false;
            if (totalCycles - gateSince < kGateCycles)
                return true;
            if (!gateOver)
            {
                gateOver = true;
                ++gateLate;
                if (gateLate <= 20u)
                    std::fprintf(stderr, "[iop-gate] interrupts off for too long at pc=%05x, letting kind %d in\\n", pc, kind);
            }
            return false;
        }
        bool dmaDue() const
        {
            for (const auto &entry : pendingDmaInterrupts)
                if (entry.second <= totalCycles)
                    return true;
            return false;
        }
#ifdef PS2X_IRQ_WORST
        // Test build: a due timer waits (up to ~1 ms) for the sound driver's next interrupts-off stretch, and the slice ends at a
        // random instruction in it. Old behaviour: the timer handler runs right there. With the gate: right after the stretch.
        bool timerDue() { return timrman.nextEventCycle(~0ull) <= totalCycles; }
        static bool soundCode(uint32_t pc) { pc &= 0x1FFFFFFFu; return pc >= 0x80400u && pc < 0x90000u; }
        uint32_t worstRandom() { worstSeed = worstSeed * 1664525u + 1013904223u; return worstSeed >> 8; }
        // true = the timer is kept waiting for a better moment
        bool worstTimerWaits()
        {
            if (!timerDue())
            {
                worstSince = ~0ull;
                return false;
            }
            if (worstSince == ~0ull)
                worstSince = totalCycles;
            if (worstHit)
            {
                worstHit = false;
                worstSince = ~0ull;
                return false;
            }
            if (totalCycles - worstSince < 37000u)
                return true;
            worstSince = ~0ull;
            return false;
        }
        uint64_t worstSince = ~0ull, worstCount = 0;
        uint32_t worstSeed = 1, worstLeft = 0;
        bool worstHit = false;
#endif
#ifdef PS2X_DMA_WORST
        // Test build: a finished sound upload (irq 0x28) waits up to ~100 ms for the 8 instructions in which the sound driver
        // writes back the flag byte 0x902c8 when it starts a piece of music, and is let in there.
        bool aimHolds(uint32_t pc)
        {
            const auto it = pendingDmaInterrupts.find(0x28);
            if (it == pendingDmaInterrupts.end() || it->second > totalCycles)
            {
                aimSince = ~0ull;
                if (totalCycles > aimKeep)
                    aimDone = false;
                return false;
            }
            if (aimDone || !aimLast())
                return false;
            if (aimSince == ~0ull)
                aimSince = totalCycles;
            pc &= 0x1FFFFFFFu;
            if ((pc >= 0x8beacu && pc <= 0x8bec4u) || (pc >= 0x8e124u && pc <= 0x8e13cu) || (pc >= 0x8e048u && pc <= 0x8e05cu))
            {
                aimDone = true;
                ++aimCount;
                std::fprintf(stderr, "[iop-aim] %llu upload interrupts aimed at the flag write, pc=%05x\\n", static_cast<unsigned long long>(aimCount), pc);
                return false;
            }
            if (totalCycles - aimSince > 11000000u)
                aimDone = true;
            return !aimDone;
        }
        // only one upload in the driver's ring: nothing starts after it
        bool aimLast() const { return ((read8(0x90302u) - read8(0x90303u)) & 7u) == 1u; }
        // Called when the driver starts its music timer (StartHardTimer, returning to ra): the flag write follows at once.
        void aimMusicStart(uint32_t ra)
        {
            ra &= 0x1FFFFFFFu;
            if (ra != 0x8bea4u && ra != 0x8e11cu && ra != 0x8e040u)
                return;
            const auto it = pendingDmaInterrupts.find(0x28);
            const bool running = it != pendingDmaInterrupts.end() && aimLast();
            ++aimStarts;
            aimHits += running;
            std::fprintf(stderr, "[iop-aim] music start %llu ra=%05x flag=%02x upload %s; hit so far %llu\\n", static_cast<unsigned long long>(aimStarts), ra, read8(0x902c8u),
                         running ? "RUNNING, finished here" : "not running", static_cast<unsigned long long>(aimHits));
            if (running)
            {
                it->second = totalCycles + 6u;
                aimDone = true;
                aimSince = totalCycles;
                aimKeep = totalCycles + 40u;
            }
        }
        uint64_t aimStarts = 0, aimHits = 0, aimKeep = 0;
        uint64_t aimSince = ~0ull, aimCount = 0;
        bool aimDone = false;
#else
        static constexpr bool aimHolds(uint32_t) { return false; }
#endif
        bool callbackDue() const { return !pendingGuestCallbacks.empty() && pendingGuestCallbacks.begin()->first <= totalCycles; }

        void servicePendingDmaInterrupts()
        {
'''),
('''            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
                bool ranFast = false;
''','''            while (!cpu.stopped && !cpu.yielded && totalInstructions - start < instructionBudget)
            {
#ifdef PS2X_IRQ_WORST
                bool worstHere = false;
                if (callDepth == 0u && memory.interruptControl() == 0u && soundCode(cpu.pc) && timerDue())
                {
                    if (worstLeft == 0u)
                        worstLeft = 1u + worstRandom() % 60u;
                    else if (--worstLeft == 0u)
                    {
                        worstHit = true;
                        if (++worstCount <= 3u || (worstCount & (worstCount - 1u)) == 0u)
                            std::fprintf(stderr, "[iop-worst] %llu sound timer ticks aimed at protected sound code, pc=%05x\\n", static_cast<unsigned long long>(worstCount), cpu.pc);
                        break;
                    }
                    worstHere = true;
                }
                else
                    worstLeft = 0u;
#else
                constexpr bool worstHere = false;
#endif
                bool ranFast = false;
'''),
('                if (iopfast::g_on && !memory.hasDmaEvent())\n', '                if (iopfast::g_on && !memory.hasDmaEvent() && !worstHere)\n'),
('''                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty())
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles))
                    servicePendingGuestCallbacks();
''','''                if (!interruptsOff()) // claude-irqgate
                {
                    gateSince = ~0ull;
                    gateOver = false;
                }
                if (!servicingDmaInterrupts && !pendingDmaInterrupts.empty() && !aimHolds(cpu.pc) &&
                    !(interruptsOff() && dmaDue() && gateHolds(0, cpu.pc, static_cast<uint32_t>(pendingDmaInterrupts.begin()->first))))
                    servicePendingDmaInterrupts();
                if (!servicingGuestCallbacks && !pendingGuestCallbacks.empty() &&
                    (!IopMemory::trimEnabled() || pendingGuestCallbacks.begin()->first <= totalCycles) &&
                    !(interruptsOff() && callbackDue() && gateHolds(1, cpu.pc, pendingGuestCallbacks.begin()->second.function)))
                    servicePendingGuestCallbacks();
'''),
('''                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
                    timrman.serviceDue(totalCycles, *this);
                    IopThread *next = kernel.beginNextReady(totalCycles);
                    if (!next)
''','''                    IopThread *next = nullptr;
                    if (gateOwner != 0) // claude-irqgate: the last slice ended with interrupts off
                    {
                        if (gateHolds(timrman.nextEventCycle(~0ull) <= totalCycles ? 2 : 3, gateOwnerPc, static_cast<uint32_t>(gateOwner)))
                            next = kernel.beginSame(gateOwner);
                        gateOwner = 0;
                    }
                    if (!next)
                    {
                    if (!aimHolds(0u))
                    servicePendingDmaInterrupts();
                    servicePendingGuestCallbacks();
#ifdef PS2X_IRQ_WORST
                    if (!worstTimerWaits())
#endif
                    {
                    const HandlerScope handler(handlerDepth);
                    timrman.serviceDue(totalCycles, *this);
                    }
                    next = kernel.beginNextReady(totalCycles);
#ifdef PS2X_IRQ_WORST
                    if (!next && timerDue())
                    {
                        worstSince = ~0ull;
                        timrman.serviceDue(totalCycles, *this);
                        next = kernel.beginNextReady(totalCycles);
                    }
#endif
                    }
                    if (!next)
'''),
('''                    sliceStartInstructions = totalInstructions;
''','''                    sliceStartInstructions = totalInstructions;
                    // claude-irqgate: interrupts are off, but by another thread that has blocked since.
                    gateIgnore = memory.interruptControl() == 0u && gateThread != next->id;
'''),
('''                    sliceThreadId = 0;
                    sliceCpu = nullptr;
                    kernel.endTimeslice(*next, kThreadReturnSentinel);
''','''                    sliceThreadId = 0;
                    sliceCpu = nullptr;
                    const bool gateYielded = next->cpu.yielded || next->cpu.stopped; // claude-irqgate
                    const int gateId = next->id;
                    const uint32_t gatePc = next->cpu.pc;
                    if (memory.interruptControl() != 0u)
                        gateThread = 0;
                    else if (!gateIgnore)
                    {
                        gateThread = gateId;
                        if (!gateYielded)
                        {
                            gateOwner = gateId;
                            gateOwnerPc = gatePc;
                        }
                    }
                    gateIgnore = false;
                    kernel.endTimeslice(*next, kThreadReturnSentinel);
'''),
('        int sliceThreadId = 0;\n','''        int sliceThreadId = 0;
        // claude-irqgate
        static constexpr uint64_t kGateCycles = 200000u;
        bool gateIgnore = false, gateOver = false;
        int gateThread = 0, gateOwner = 0;
        uint32_t gateOwnerPc = 0, gateSeen = 0;
        uint64_t gateSince = ~0ull, gateLate = 0, gateReport = 0;
        uint64_t gateHits[4] = {};
'''),
])
patch('emulator/iop_emulator.cpp', [("""            if (libIs(lib, call.library, IopLib::timrman, "timrman") && """, """#ifdef PS2X_DMA_WORST
            if ((call.ordinal == 23u || call.ordinal == 24u) && std::strcmp(call.library.c_str(), "timrman") == 0)
                aimMusicStart(cpu.gpr[31]);
#endif
            if (libIs(lib, call.library, IopLib::timrman, "timrman") && """)])
patch('emulator/iop_emulator.cpp', [("""                        for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
                            nextWake = std::min(nextWake, completionCycle);
""", """                        for (const auto &[irq, completionCycle] : pendingDmaInterrupts)
#ifdef PS2X_DMA_WORST
                            nextWake = std::min(nextWake, std::max(completionCycle, totalCycles + 2000u));
#else
                            nextWake = std::min(nextWake, completionCycle);
#endif
""")])
patch('emulator/iop_emulator.cpp', [
("                    (void)intrman.dispatchInterrupt(irq, *this);\n", "                    const HandlerScope handler(handlerDepth);\n                    (void)intrman.dispatchInterrupt(irq, *this);\n"),
("                        const uint32_t rearm = callFunction(callback.function,\n", "                        const HandlerScope handler(handlerDepth);\n                        const uint32_t rearm = callFunction(callback.function,\n"),
("        return m_impl->rpc.deliverEeCommand(commandId, packet, packetSize, *m_impl);\n", "        const Impl::HandlerScope handler(m_impl->handlerDepth);\n        return m_impl->rpc.deliverEeCommand(commandId, packet, packetSize, *m_impl);\n"),
])
print('patched', src)
