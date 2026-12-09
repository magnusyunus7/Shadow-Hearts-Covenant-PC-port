# Patches ps2_runtime_fusion.cpp (copied from claude-heapfast) with per-flip frame statistics
# (claude-steady). Printed every 5 s with the [frame:rate] line (PS2X_FRAME_RATE_LOG):
#   [frame:steady] flips N, vblanks per flip histogram 1/2/3/4/5/6+, speed jerk J, host jitter H ms
# A flip is a change of the displayed frame buffer seen by the presentation latch. For each flip i:
# speed_i = vblanks since the last flip / (host seconds since the last flip * 60); jerk = mean
# |speed_i - speed_i-1|, host jitter = mean |dt_i - dt_i-1| in ms. Steady motion (even slow) = low
# jerk and jitter.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-heapfast' / 'ps2_runtime_fusion.cpp').read_text(encoding='utf-8')
assert 'claude-steady' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;''',
    '''    // claude-steady: per-flip statistics (see patch_frames.py).
    static const bool steadyLog = std::getenv("PS2X_FRAME_RATE_LOG") != nullptr;
    if (steadyLog && steadyFlip)
    {
        using Clock = std::chrono::steady_clock;
        static Clock::time_point lastFlip{}, windowStart{};
        static uint64_t lastTick = 0;
        static double lastSpeed = -1.0, lastDt = -1.0, jerkSum = 0.0, jitterSum = 0.0;
        static uint32_t flips = 0, jerkN = 0, jitterN = 0, hist[6] = {};
        const auto now = Clock::now();
        if (lastFlip != Clock::time_point{} && currentTick > lastTick)
        {
            const double dt = std::chrono::duration<double>(now - lastFlip).count();
            const uint64_t dtick = currentTick - lastTick;
            ++flips;
            ++hist[std::min<uint64_t>(dtick, 6u) - 1u];
            if (dt > 0.0 && dt < 0.5)
            {
                const double speed = static_cast<double>(dtick) / (dt * 60.0);
                if (lastSpeed >= 0.0)
                {
                    jerkSum += std::fabs(speed - lastSpeed);
                    ++jerkN;
                }
                if (lastDt >= 0.0)
                {
                    jitterSum += std::fabs(dt - lastDt) * 1000.0;
                    ++jitterN;
                }
                lastSpeed = speed;
                lastDt = dt;
            }
            else
                lastSpeed = lastDt = -1.0;
        }
        if (windowStart == Clock::time_point{})
            windowStart = now;
        if (now - windowStart >= std::chrono::seconds(5))
        {
            std::fprintf(stderr, "[frame:steady] flips %u, vblanks per flip %u/%u/%u/%u/%u/%u, speed jerk %.3f, host jitter %.1f ms\\n",
                         flips, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5],
                         jerkN ? jerkSum / jerkN : 0.0, jitterN ? jitterSum / jitterN : 0.0);
            windowStart = now;
            flips = jerkN = jitterN = 0;
            jerkSum = jitterSum = 0.0;
            std::fill(std::begin(hist), std::end(hist), 0u);
        }
        lastFlip = now;
        lastTick = currentTick;
    }
    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;''')

# Latch also while flips wait in the GS frontend's flip queue (patch_flipq.py), one per host frame.
sub('''    const bool needsLatch = !s_hasLatchedInitialFrame || currentTick != s_lastPresentationTick;''',
    '''    const bool needsLatch = !s_hasLatchedInitialFrame || currentTick != s_lastPresentationTick ||
                            ps2x_gsHeldFlips() > 0u; // claude-steady''')

# Even frame pacing (PS2X_FRAME_PACE, default on). In slow scenes the game's frames reach the
# presentation latch in bursts (two flips one host frame apart, then a long gap). A new frame that
# arrives sooner than the recent average interval (x 0.97) after the last shown one waits, at
# most until the next frame arrives, and is then shown on time. Frames that arrive evenly are
# shown at once (no added delay at full speed). PS2X_FRAME_PACE=0 = show each frame at once.
sub('static void UploadFrame(Texture2D &tex, PS2Runtime *rt, uint32_t &outWidth, uint32_t &outHeight)\n{',
    """namespace
{
    // claude-steady: even frame pacing (see patch_frames.py). Main thread only.
    struct FramePacer
    {
        using Clock = std::chrono::steady_clock;
        bool on = true;
        // Up to two frames wait for their turn (frames reach this thread about one game frame
        // after their vblank, so the next one often comes before the last one's turn).
        struct Waiting
        {
            std::vector<uint8_t> pixels;
            uint32_t w = 0u, h = 0u;
            Clock::time_point due{}, since{};
        };
        Waiting q[2];
        int qHead = 0, qCount = 0;
        bool hasPending = false;
        uint32_t texW = 0u, texH = 0u;
        Clock::time_point lastArrival{}, lastShown{};
        double interval = 1.0 / 30.0; // recent average time between arriving frames (s)
        double lag = 0.0;             // how late frames reach this thread after their vblank (s)
        // statistics for the [frame:pace] line
        double lastShownDt = -1.0, shownJitterSum = 0.0;
        uint32_t shownJitterN = 0u, held = 0u;

        FramePacer()
        {
            const char *v = std::getenv("PS2X_FRAME_PACE");
            on = !(v && v[0] == '0');
            std::fprintf(stderr, on ? "[frame:pace] even frame pacing on (PS2X_FRAME_PACE=0 = off)\\n"
                                    : "[frame:pace] even frame pacing off (PS2X_FRAME_PACE=0)\\n");
        }

        // newFrame = false: the same game frame again (a latch without a flip); it does not
        // count as a shown frame for the pacing.
        void show(Texture2D &tex, const std::vector<uint8_t> &pixels, uint32_t w, uint32_t h, Clock::time_point now,
                  bool newFrame = true)
        {
            UpdateTexture(tex, pixels.data());
            texW = w;
            texH = h;
            if (!newFrame)
                return;
            if (lastShown != Clock::time_point{})
            {
                const double dt = std::chrono::duration<double>(now - lastShown).count();
                if (dt < 0.5 && lastShownDt >= 0.0)
                {
                    shownJitterSum += std::fabs(dt - lastShownDt) * 1000.0;
                    ++shownJitterN;
                }
                lastShownDt = dt < 0.5 ? dt : -1.0;
            }
            lastShown = now;
        }

        void showOldest(Texture2D &tex, Clock::time_point now)
        {
            Waiting &f = q[qHead];
            show(tex, f.pixels, f.w, f.h, now);
            qHead ^= 1;
            --qCount;
            hasPending = qCount > 0;
        }

        // With the flip queue (patch_flipq.py) each frame comes with the time of its vblank (src)
        // and is shown at src + lag (lag: up at once, down slowly), so frames are shown with the
        // spacing the game made them. Without src, a frame waits until the average interval
        // (x 0.97) after the one before it.
        void arrive(Texture2D &tex, std::vector<uint8_t> &pixels, uint32_t w, uint32_t h, Clock::time_point now,
                    Clock::time_point src = {})
        {
            if (lastArrival != Clock::time_point{})
            {
                const double dt = std::chrono::duration<double>(now - lastArrival).count();
                if (dt < 0.25)
                    interval += 0.15 * (dt - interval);
            }
            lastArrival = now;
            if (qCount == 2)
                showOldest(tex, now); // no room: the oldest goes now
            Clock::time_point due;
            if (src != Clock::time_point{} && src <= now)
            {
                const double l = std::chrono::duration<double>(now - src).count();
                if (l > 0.1)
                    due = now; // a stall: no waiting
                else
                {
                    lag = l > lag ? l : lag + 0.02 * (l - lag);
                    due = src + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(lag));
                }
            }
            else
            {
                const Clock::time_point base = qCount > 0 ? q[qHead].due : lastShown;
                due = base + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(interval * 0.97));
            }
            Waiting &f = q[(qHead + qCount) & 1];
            f.pixels.swap(pixels);
            f.w = w;
            f.h = h;
            f.due = due;
            f.since = now;
            ++qCount;
            hasPending = true;
            poll(tex, now);
            if (hasPending)
                ++held;
        }

        // Every host frame: show the oldest waiting frame once its turn has come (one per host
        // frame, so each is on screen for at least one).
        void poll(Texture2D &tex, Clock::time_point now)
        {
            if (qCount == 0)
                return;
            const Waiting &f = q[qHead];
            const double waited = std::chrono::duration<double>(now - f.since).count();
            if (now + std::chrono::milliseconds(3) >= f.due || waited >= 0.1)
                showOldest(tex, now);
        }
    };
    FramePacer &framePacer()
    {
        static FramePacer p;
        return p;
    }
}
// claude-steady: flip queue in the GS frontend (patch_flipq.py).
bool ps2x_gsPresentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops);
uint32_t ps2x_gsHeldFlips();

static void UploadFrame(Texture2D &tex, PS2Runtime *rt, uint32_t &outWidth, uint32_t &outHeight)
{""")
sub("""    else if (s_hasUploadedFrame)
    {
        outWidth = (s_lastWidth != 0u) ? s_lastWidth : FB_WIDTH;""",
    """    else if (s_hasUploadedFrame)
    {
        if (framePacer().on) // claude-steady: a waiting frame may be due
        {
            framePacer().poll(tex, std::chrono::steady_clock::now());
            outWidth = framePacer().texW ? framePacer().texW : FB_WIDTH;
            outHeight = framePacer().texH ? framePacer().texH : DEFAULT_DISPLAY_HEIGHT;
            return;
        }
        outWidth = (s_lastWidth != 0u) ? s_lastWidth : FB_WIDTH;""")
sub("""    // claude-steady: per-flip statistics (see patch_frames.py).""",
    """    // claude-steady: with the flip queue, Present() says whether it showed a flip and when its
    // vblank was; else a changed display buffer is a flip.
    bool queueFlip = false;
    std::chrono::steady_clock::time_point queueAt{};
    uint32_t queueLeft = 0u;
    uint64_t queueDrops = 0u;
    const bool queued = ps2x_gsPresentInfo(queueFlip, queueAt, queueLeft, queueDrops);
    const bool steadyFlip = queued ? queueFlip : displayFbp != s_lastDisplayFbp;
    // claude-steady: per-flip statistics (see patch_frames.py).""")
sub("""                         jerkN ? jerkSum / jerkN : 0.0, jitterN ? jitterSum / jitterN : 0.0);""",
    """                         jerkN ? jerkSum / jerkN : 0.0, jitterN ? jitterSum / jitterN : 0.0);
            FramePacer &fp = framePacer();
            if (fp.on)
            {
                std::fprintf(stderr, "[frame:pace] shown jitter %.1f ms, frames held %u, interval %.1f ms, lag %.1f ms, flips dropped %llu\\n",
                             fp.shownJitterN ? fp.shownJitterSum / fp.shownJitterN : 0.0, fp.held, fp.interval * 1000.0, fp.lag * 1000.0,
                             static_cast<unsigned long long>(queueDrops));
                fp.shownJitterSum = 0.0;
                fp.shownJitterN = fp.held = 0u;
            }""")
sub("""    UpdateTexture(tex, s_uploadBuffer.data());
""", """    // claude-steady: frames go through the pacer; while one waits, other latches of the
    // same buffer are not shown (the waiting copy is that buffer already).
    FramePacer &pacer = framePacer();
    if (!pacer.on)
        UpdateTexture(tex, s_uploadBuffer.data());
    else if (steadyFlip)
        pacer.arrive(tex, s_uploadBuffer, width, height, std::chrono::steady_clock::now(),
                     queued ? queueAt : std::chrono::steady_clock::time_point{});
    else if (!pacer.hasPending)
        pacer.show(tex, s_uploadBuffer, width, height, std::chrono::steady_clock::now(), false);
    if (s_uploadBuffer.size() != DEFAULT_FB_SIZE)
        s_uploadBuffer.assign(DEFAULT_FB_SIZE, 0u); // swapped with an empty pending buffer
""")
sub("""    outWidth = width;
    outHeight = height;
    s_hasUploadedFrame = true;
}""", """    outWidth = width;
    outHeight = height;
    if (pacer.on && pacer.texW != 0u)
    {
        outWidth = pacer.texW;
        outHeight = pacer.texH;
    }
    s_hasUploadedFrame = true;
}""")

if '#include <cmath>' not in src:
    sub('#include <chrono>\n', '#include <chrono>\n#include <cmath>\n')
(here / 'ps2_runtime_fusion.cpp').write_text(src, encoding='utf-8')
print('patched')
