    const char *stallPath = std::getenv("PS2X_SHC_BATTLE_STALL_CAPTURE");
    const bool watchBattle = stallPath && *stallPath;
    uint32_t stallSampleCountdown = 0;
    BattleStallWatch stallWatch;
    const auto isBattle = [&] {
        return Ps2FastRead32(m_rdram, 0x45ea80u) == 0x336f574du &&
               Ps2FastRead32(m_rdram, 0x45ea84u) == 2u;
    };
    const auto captureStall = [&] {
        const uint64_t dma = m_runtime.memory().dmaStartCount();
        if (!stallWatch.observe(BattleStallWatch::Clock::now(), isBattle(), dma))
            return;

        // Sample from the EE executor where no other guest thread is executing.
        publishSnapshot();
        const auto info = snapshot();
        std::fprintf(stderr, "[battle-stall] vsync=%llu dma=%llu running=%d\n",
                     static_cast<unsigned long long>(m_vsyncTick),
                     static_cast<unsigned long long>(dma), info.runningThreadId);
        for (const auto &t : info.threads)
        {
            std::fprintf(stderr, "[battle-stall:thread] id=%d st=%u wait=%u/%d pc=%08x ra=%08x sp=%08x "
                         "entry=%08x base=%08x invocation=%d s0=%08x s1=%08x v0=%08x v1=%08x\n",
                         t.id, static_cast<unsigned>(t.status), static_cast<unsigned>(t.waitReason),
                         t.waitId, t.pc, t.ra, t.sp, t.entry, t.baseContextPc, t.topInvocationKind,
                         t.dbgRegs[0], t.dbgRegs[1], t.dbgRegs[2], t.dbgRegs[3]);
        }
        for (const auto &s : info.semaphores)
            std::fprintf(stderr, "[battle-stall:sema] id=%d count=%d waiters=%u\n",
                         s.id, s.count, s.waiters);
        for (const auto &e : info.eventFlags)
            std::fprintf(stderr, "[battle-stall:event] id=%d bits=%08x waiters=%u\n",
                         e.id, e.bits, e.waiters);
        for (uint32_t i = 0; i < 64; ++i)
        {
            const auto &r = g_dispatchRing[(g_dispatchRingPos + i) % 64];
            if (r.entered)
                std::fprintf(stderr, "[battle-stall:dispatch] id=%d enter=%08x return=%08x "
                             "ra=%08x>%08x sp=%08x>%08x invocation=%d\n", r.thread, r.entered, r.returned,
                             r.raIn, r.raOut, r.spIn, r.spOut, r.invKind);
        }
        bool saved = false;
        if (FILE *capture = std::fopen(stallPath, "wb"))
        {
            const bool complete = std::fwrite(m_rdram, 1, PS2_RAM_SIZE, capture) == PS2_RAM_SIZE;
            saved = std::fclose(capture) == 0 && complete;
        }
        std::fprintf(stderr, "[battle-stall] %s %s\n", saved ? "saved RAM to" : "RAM capture failed at", stallPath);
        std::fflush(stderr);
    };
