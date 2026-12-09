# EeScheduler.cpp for claude-steady: claude-pace's (eased vblank pacing) with
# * the pacer off unless PS2X_PACE=1;
# * PS2X_VBLANK_MAX_DEBT_US: the vblank debt limit in microseconds instead of whole periods
#   (PS2X_VBLANK_MAX_DEBT), so a late vblank can be not repaid at all beyond timer jitter.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-pace' / 'EeScheduler.cpp').read_text(encoding='utf-8')
assert 'claude-steady' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''            const char *v = std::getenv("PS2X_PACE");
            on = !(v && v[0] == '0');''',
    '''            const char *v = std::getenv("PS2X_PACE");
            on = v && v[0] == '1'; // claude-steady: opt-in''')
sub('''                if (maxDebt > 0)
                {
                    const auto floor = std::chrono::steady_clock::now() - kVBlankPeriod * maxDebt;''',
    '''                // claude-steady: PS2X_VBLANK_MAX_DEBT_US = the limit in microseconds.
                static const long long maxDebtUs = []
                {
                    const char *v = std::getenv("PS2X_VBLANK_MAX_DEBT_US");
                    const long long us = v && *v ? std::atoll(v) : -1;
                    if (us >= 0)
                        std::fprintf(stderr, "[vblank-debt] limit %lld us (PS2X_VBLANK_MAX_DEBT_US)\\n", us);
                    return us;
                }();
                if (maxDebt > 0 || maxDebtUs >= 0)
                {
                    const auto floor = std::chrono::steady_clock::now() -
                                       (maxDebtUs >= 0 ? std::chrono::steady_clock::duration(std::chrono::microseconds(maxDebtUs))
                                                       : std::chrono::steady_clock::duration(kVBlankPeriod * maxDebt));''')
# Flip statistics at the source (with PS2X_FRAME_RATE_LOG): at each vblank, a change of the
# display buffer registers is a game flip; every 5 s:
#   [flip:src] flips N, vblanks per flip 1/2/3/4/5/6+, speed jerk J, host jitter H ms
sub("""        ps2x_gsVsyncMark(m_runtime.memory().gs()); // threaded GS: snapshot for presentation
""", """        ps2x_gsVsyncMark(m_runtime.memory().gs()); // threaded GS: snapshot for presentation
        {
            // claude-steady: flip statistics at the source (see patch_sched.py).
            static const bool flipLog = std::getenv("PS2X_FRAME_RATE_LOG") != nullptr;
            if (flipLog)
            {
                using Clock = std::chrono::steady_clock;
                static uint64_t lastFb = ~0ull, lastTick = 0;
                static Clock::time_point lastFlip{}, windowStart{};
                static double lastSpeed = -1.0, lastDt = -1.0, jerkSum = 0.0, jitterSum = 0.0;
                static uint32_t flips = 0, jerkN = 0, jitterN = 0, hist[6] = {};
                const auto &g = m_runtime.memory().gs();
                const uint64_t fb = (g.dispfb1 & 0x1FFull) | ((g.dispfb2 & 0x1FFull) << 9);
                const auto now = Clock::now();
                if (fb != lastFb)
                {
                    if (lastFlip != Clock::time_point{} && m_vsyncTick > lastTick)
                    {
                        const double dt = std::chrono::duration<double>(now - lastFlip).count();
                        const uint64_t dtick = m_vsyncTick - lastTick;
                        ++flips;
                        ++hist[std::min<uint64_t>(dtick, 6u) - 1u];
                        if (dt > 0.0 && dt < 0.5)
                        {
                            const double speed = static_cast<double>(dtick) / (dt * 60.0);
                            if (lastSpeed >= 0.0) { jerkSum += std::fabs(speed - lastSpeed); ++jerkN; }
                            if (lastDt >= 0.0) { jitterSum += std::fabs(dt - lastDt) * 1000.0; ++jitterN; }
                            lastSpeed = speed;
                            lastDt = dt;
                        }
                        else
                            lastSpeed = lastDt = -1.0;
                    }
                    lastFb = fb;
                    lastFlip = now;
                    lastTick = m_vsyncTick;
                }
                if (windowStart == Clock::time_point{})
                    windowStart = now;
                if (now - windowStart >= std::chrono::seconds(5))
                {
                    std::fprintf(stderr, "[flip:src] flips %u, vblanks per flip %u/%u/%u/%u/%u/%u, speed jerk %.3f, host jitter %.1f ms@@N@@",
                                 flips, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5],
                                 jerkN ? jerkSum / jerkN : 0.0, jitterN ? jitterSum / jitterN : 0.0);
                    windowStart = now;
                    flips = jerkN = jitterN = 0;
                    jerkSum = jitterSum = 0.0;
                    std::fill(std::begin(hist), std::end(hist), 0u);
                }
            }
        }
""".replace('@@N@@', chr(92) + 'n'))
(here / 'EeScheduler.cpp').write_text(src, encoding='utf-8')
print('patched')
