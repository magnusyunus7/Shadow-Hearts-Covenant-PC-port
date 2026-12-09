# Writes GS_FRONTEND.cpp: claude-present's GS frontend with a flip queue (claude-steady,
# PS2X_FLIP_QUEUE, default on).
#
# The GS thread copies VRAM at every guest vblank into one of a few snapshot slots, and the window
# thread showed whichever snapshot was newest when it looked (about 60 times a second, slower while
# it converts a frame). In bench battles the game flipped evenly every 2 vblanks (26 frames/s,
# timing within 5 ms), but about 1 frame in 10 was replaced by the next before the window thread
# saw it, and the rest were seen up to a host frame late: shown frame times varied by 21 ms.
#
# Now a snapshot whose display buffer differs from the previous one (a flip) is kept until the
# window thread has taken it (5 slots instead of 3; when every free slot holds a waiting flip, the
# oldest is dropped rather than stalling the GS thread). Present() returns the oldest waiting flip
# first. ps2x_gsPresentInfo() tells the caller whether that was a flip, when its vblank happened and
# how many flips still wait, so the window thread can show them at the game's own pace.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-present' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')
assert 'claude-steady' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


# vblank time on the mark
sub('''            uint64_t regs[7]{};
        };''', '''            uint64_t regs[7]{};
            std::chrono::steady_clock::time_point at{}; // claude-steady: VsyncMark time
        };''')
sub('''            Command c;
            c.kind = Kind::VsyncMark;
            for (int i = 0; i < 7; ++i)
                c.regs[i] = regs[i];''', '''            Command c;
            c.kind = Kind::VsyncMark;
            for (int i = 0; i < 7; ++i)
                c.regs[i] = regs[i];
            c.at = std::chrono::steady_clock::now(); // claude-steady''')

# slots
sub('''            uint32_t readers = 0; // Present calls using this slot now
        };
        MarkSlot m_slots[3];
        int m_latestSlot = -1;''', '''            uint32_t readers = 0; // Present calls using this slot now
            // claude-steady: flip queue
            uint64_t seq = 0;
            std::chrono::steady_clock::time_point at{};
            bool held = false; // a flip the window thread has not taken yet
        };
        static constexpr int kSlots = 5; // claude-steady: was 3
        MarkSlot m_slots[kSlots];
        int m_latestSlot = -1;
        uint64_t m_snapSeq = 0, m_prevFb = ~0ull, m_flipDrops = 0;
        uint32_t m_heldCount = 0;
        bool m_lastPresentFlip = false;
        uint64_t m_lastPresentSeq = 0;
        std::chrono::steady_clock::time_point m_lastPresentAt{};

    public:
        static bool flipQueue()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_FLIP_QUEUE");
                const bool r = !(v && v[0] == '0');
                std::fprintf(stderr, r ? "[flipq] flip queue on: every game frame reaches the window (PS2X_FLIP_QUEUE=0 = off)\\n"
                                       : "[flipq] flip queue off (PS2X_FLIP_QUEUE=0)\\n");
                return r;
            }();
            return on;
        }
        // claude-steady: what the last Present() showed (see patch_flipq.py).
        void presentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops)
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            flip = m_lastPresentFlip;
            at = m_lastPresentAt;
            heldLeft = m_heldCount;
            drops = m_flipDrops;
        }
        uint32_t heldFlips()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_heldCount;
        }

    private:''')
sub('''                // Three slots, at most one newest and (normally) one being shown: one is free.
                m_slotCv.wait(lock, [&] {
                    for (int i = 0; i < 3; ++i)
                        if (i != m_latestSlot && m_slots[i].readers == 0u)
                            return true;
                    return false;
                });
                for (int i = 0; i < 3 && target < 0; ++i)
                    if (i != m_latestSlot && m_slots[i].readers == 0u)
                        target = i;
                MarkSlot &s = m_slots[target];''', '''                // claude-steady: a slot nobody reads that is not the newest and holds no waiting
                // flip; if every such slot holds one, the oldest waiting flip is dropped.
                const auto pick = [&]
                {
                    int best = -1;
                    for (int i = 0; i < kSlots; ++i)
                    {
                        if (i == m_latestSlot || m_slots[i].readers != 0u)
                            continue;
                        if (!m_slots[i].held)
                            return i;
                        if (best < 0 || m_slots[i].seq < m_slots[best].seq)
                            best = i;
                    }
                    return best;
                };
                m_slotCv.wait(lock, [&] { return pick() >= 0; });
                target = pick();
                MarkSlot &s = m_slots[target];
                if (s.held)
                {
                    s.held = false;
                    --m_heldCount;
                    ++m_flipDrops;
                }''')
sub('''                if (m_vram && m_vramSize == size)
                {
                    m_latestSlot = target;
                    m_hasMark = true;
                }''', '''                if (m_vram && m_vramSize == size)
                {
                    m_latestSlot = target;
                    m_hasMark = true;
                    // claude-steady: a changed display buffer is a flip; keep it for the window.
                    const uint64_t fb = (c.regs[2] & 0x1FFull) | ((c.regs[4] & 0x1FFull) << 9);
                    s.seq = ++m_snapSeq;
                    s.at = c.at;
                    s.held = flipQueue() && m_prevFb != ~0ull && fb != m_prevFb;
                    if (s.held)
                        ++m_heldCount;
                    m_prevFb = fb;
                }''')
sub('''                    std::lock_guard<std::mutex> lock(m_markMutex);
                    slot = m_latestSlot;
                    if (slot >= 0)
                    {
                        MarkSlot &s = m_slots[slot];
                        ++s.readers;''', '''                    std::lock_guard<std::mutex> lock(m_markMutex);
                    slot = m_latestSlot;
                    // claude-steady: the oldest waiting flip first.
                    int oldestHeld = -1;
                    for (int i = 0; i < kSlots; ++i)
                        if (m_slots[i].held && (oldestHeld < 0 || m_slots[i].seq < m_slots[oldestHeld].seq))
                            oldestHeld = i;
                    m_lastPresentFlip = oldestHeld >= 0;
                    if (oldestHeld >= 0)
                    {
                        slot = oldestHeld;
                        m_slots[slot].held = false;
                        --m_heldCount;
                    }
                    if (slot >= 0)
                    {
                        m_lastPresentSeq = m_slots[slot].seq;
                        m_lastPresentAt = m_slots[slot].at;
                    }
                    if (slot >= 0)
                    {
                        MarkSlot &s = m_slots[slot];
                        ++s.readers;''')
# reset/initialize: clear the queue
for fn in ('Initialize', 'Reset'):
    pass
sub('''            m_hasMark = false;
            m_latestSlot = -1;
        }''', '''            m_hasMark = false;
            m_latestSlot = -1;
            for (MarkSlot &s : m_slots) // claude-steady
                s.held = false;
            m_heldCount = 0;
            m_prevFb = ~0ull;
        }''', count=2)

sub('''void ps2x_gsVsyncMark(const GSRegisters &regs)
{''', '''// claude-steady: flip queue state for the window thread (see patch_flipq.py).
bool ps2x_gsPresentInfo(bool &flip, std::chrono::steady_clock::time_point &at, uint32_t &heldLeft, uint64_t &drops)
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    if (!backend || !GSThreadedBackend::flipQueue())
        return false;
    backend->presentInfo(flip, at, heldLeft, drops);
    return true;
}

uint32_t ps2x_gsHeldFlips()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend && GSThreadedBackend::flipQueue() ? backend->heldFlips() : 0u;
}

void ps2x_gsVsyncMark(const GSRegisters &regs)
{''')
(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('patched')
