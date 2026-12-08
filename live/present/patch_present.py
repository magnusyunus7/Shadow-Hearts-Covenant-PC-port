# Writes GS_FRONTEND.cpp: claude-menusprite's GS frontend where the host's presentation thread no
# longer waits for the GS state lock while the GS feeder sleeps holding it.
#
# Bench, save-point menu in the user's dungeon save: the game rendered ~45 frames per second, but
# only ~10 reached the screen. Profile: the main thread spent 89% of its time in
# GS::latchHostPresentationFrame waiting for m_stateMutex. The thread that feeds the GS
# (processGIFPacket) holds that lock for a whole GIF packet, and when the GS thread's command queue
# is full it sleeps inside GSThreadedBackend::push still holding it (8.4 s of every 10 s in that
# menu). The presentation thread only got the lock in the short gaps between packets.
#
# Now:
# * Every m_stateMutex lock in this file goes through StateLock, which counts the thread's lock
#   depth. A thread that is about to sleep in push() or drain() while holding the lock moves a
#   generation counter to odd before it sleeps and back to even when it wakes.
# * latchHostPresentationFrame tries the lock (while it tries, other threads hold off taking it for
#   up to 2 ms, so a thread that takes and drops the lock in a loop cannot starve it). If it is busy
#   and the counter is odd, the holder is asleep, and nothing can change the GS state until it wakes (every change needs the lock), so the
#   request is read without the lock and used only if the counter did not move meanwhile (else it
#   tries again).
# * The debugger's present event, which also needed the lock, is kept and recorded the next time
#   the lock is free.
# What is presented is read from the same state; only the wait is gone.
# PS2X_PRESENT_NOWAIT=0 = always wait for the lock (old).
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-menusprite' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')
assert 'claude-present' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''uint32_t g_ps2xStatPrims = 0u;

namespace
{
''', '''uint32_t g_ps2xStatPrims = 0u;

namespace
{
    // claude-present (see patch_present.py): GS state lock depth of this thread, and a counter
    // that is odd while a thread holding the state lock sleeps in the GS command queue.
    thread_local int t_stateDepth = 0;
    std::atomic<uint64_t> g_holderAsleep{0};
    // Set while the presentation thread waits for the state lock: other threads hold off taking
    // it (up to 2 ms) so the presenter gets it when the current holder lets go.
    std::atomic<bool> g_presenterWaiting{false};

    struct StateLock
    {
        std::recursive_mutex &m;
        explicit StateLock(std::recursive_mutex &x) : m(x)
        {
            if (t_stateDepth == 0 && g_presenterWaiting.load(std::memory_order_relaxed))
            {
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
                while (g_presenterWaiting.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < until)
                    std::this_thread::yield();
            }
            m.lock();
            ++t_stateDepth;
        }
        ~StateLock()
        {
            --t_stateDepth;
            m.unlock();
        }
        StateLock(const StateLock &) = delete;
        StateLock &operator=(const StateLock &) = delete;
    };

    // Marks a sleep of the state lock holder (no-op for threads that do not hold it).
    struct HolderSleep
    {
        const bool holder = t_stateDepth > 0;
        HolderSleep()
        {
            if (holder)
                g_holderAsleep.fetch_add(1u, std::memory_order_seq_cst);
        }
        ~HolderSleep()
        {
            if (holder)
                g_holderAsleep.fetch_add(1u, std::memory_order_seq_cst);
        }
    };

    bool presentNoWait()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_PRESENT_NOWAIT");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-present] %s\\n",
                         enabled ? "presentation reads the GS state while the GS feeder sleeps holding it"
                                 : "presentation waits for the GS state lock (PS2X_PRESENT_NOWAIT=0)");
            return enabled;
        }();
        return on;
    }

    // Debugger present event that could not be recorded (state lock busy); main thread only.
    struct PendingPresentEvent
    {
        bool has = false;
        uint32_t displayFbp = 0u, sourceFbp = 0u, width = 0u, height = 0u;
        bool usedPreferred = false;
    };
    PendingPresentEvent g_pendingPresentEvent;
''')

sub('''            std::unique_lock<std::mutex> lock(m_mutex);
            m_spaceCv.wait(lock, [this] { return m_queue.size() < maxQueued(); });''',
    '''            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_queue.size() >= maxQueued())
            {
                HolderSleep asleep; // claude-present
                m_spaceCv.wait(lock, [this] { return m_queue.size() < maxQueued(); });
            }''')

sub('''            const uint64_t target = m_submitted;
            m_doneCv.wait(lock, [this, target] { return m_completed >= target; });''',
    '''            const uint64_t target = m_submitted;
            if (m_completed < target)
            {
                HolderSleep asleep; // claude-present
                m_doneCv.wait(lock, [this, target] { return m_completed >= target; });
            }''')

# The latch: try the lock, or read while the holder sleeps.
sub('''void GS::latchHostPresentationFrame()
{
    GSPresentationRequest request{};
    {
        std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
        if (!m_backend || !m_privRegs)
        {
            std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
            m_hostPresentationFrame.clear();
            m_hasHostPresentationFrame = false;
            m_hostPresentationWidth = m_hostPresentationHeight = 0u;
            return;
        }
        request = buildPresentationRequestUnlocked();
    }''', '''void GS::latchHostPresentationFrame()
{
    GSPresentationRequest request{};
    // claude-present: the state lock, or (while its holder sleeps in the GS queue) a read of the
    // state it cannot change until it wakes.
    bool locked = !presentNoWait();
    if (locked)
        m_stateMutex.lock();
    else
    {
        g_presenterWaiting.store(true, std::memory_order_seq_cst);
        for (uint32_t spin = 0;; ++spin)
        {
            if (m_stateMutex.try_lock())
            {
                locked = true;
                break;
            }
            const uint64_t g = g_holderAsleep.load(std::memory_order_seq_cst);
            if ((g & 1u) != 0u)
            {
                if (!m_backend || !m_privRegs)
                    continue; // backend being swapped: take the lock
                const GSPresentationRequest r = buildPresentationRequestUnlocked();
                if (g_holderAsleep.load(std::memory_order_seq_cst) == g)
                {
                    request = r;
                    break;
                }
                continue;
            }
            if ((spin & 63u) == 63u)
                std::this_thread::yield();
            else
                _mm_pause();
        }
        g_presenterWaiting.store(false, std::memory_order_seq_cst);
    }
    if (locked)
    {
        ++t_stateDepth;
        struct Unlock
        {
            std::recursive_mutex &m;
            ~Unlock()
            {
                --t_stateDepth;
                m.unlock();
            }
        } unlock{m_stateMutex};
        if (g_pendingPresentEvent.has)
        {
            const PendingPresentEvent e = g_pendingPresentEvent;
            g_pendingPresentEvent.has = false;
            recordPresentDebugEventUnlocked(e.displayFbp, e.sourceFbp, e.width, e.height, e.usedPreferred);
        }
        if (!m_backend || !m_privRegs)
        {
            std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
            m_hostPresentationFrame.clear();
            m_hasHostPresentationFrame = false;
            m_hostPresentationWidth = m_hostPresentationHeight = 0u;
            return;
        }
        request = buildPresentationRequestUnlocked();
    }''')

sub('''    if (hasFrame)
    {
        std::lock_guard<std::recursive_mutex> lock(m_stateMutex);
        recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
    }
}''', '''    if (hasFrame)
    {
        // claude-present: recorded now if the state lock is free, else at the next latch.
        if (!presentNoWait())
        {
            StateLock lock(m_stateMutex);
            recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
        }
        else if (m_stateMutex.try_lock())
        {
            ++t_stateDepth;
            recordPresentDebugEventUnlocked(displayFbp, sourceFbp, width, height, usedPreferred);
            --t_stateDepth;
            m_stateMutex.unlock();
        }
        else
            g_pendingPresentEvent = {true, displayFbp, sourceFbp, width, height, usedPreferred};
    }
}''')

# Every other state lock counts its depth.
n = src.count('std::lock_guard<std::recursive_mutex> lock(m_stateMutex);')
assert n == 17, n
src = src.replace('std::lock_guard<std::recursive_mutex> lock(m_stateMutex);', 'StateLock lock(m_stateMutex);')
assert 'm_stateMutex.lock()' in src

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'GS_FRONTEND.cpp')
