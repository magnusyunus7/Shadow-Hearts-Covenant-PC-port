# Writes this folder's GS_FRONTEND.cpp: claude-gsasync2's GS frontend, but the VBlank snapshot that the
# window shows (takeVsyncSnapshot / Present) uses three buffers. The GS thread fills a buffer that is
# neither the newest one nor one the window thread is reading, so it never waits for a Present (the
# window thread used to hold the snapshot lock while it copied and converted the frame), and the 4 MB
# copy is split over the system thread pool. Same pictures: every buffer is a full VRAM copy taken at
# the same point as before. PS2X_GS_SNAP_SLOTS=0 = old single buffer; PS2X_GS_SNAP_PAR=0 = one-thread
# copy. With PS2X_GS_PARSTATS the [gs:par] line adds "snap=count/copy ms/lock ms".
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gsasync2' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:100], src.count(old))
    src = src.replace(old, new)


sub('#include <emmintrin.h>\n', '#include <emmintrin.h>\n#include <execution>\n')

# 1. Members: three snapshot slots next to the old single buffer.
sub('''        GSCpuBackend m_presentBackend;
        bool m_presentBackendReady = false;
''', '''        GSCpuBackend m_presentBackend;
        bool m_presentBackendReady = false;
        // claude-vsyncsnap: snapshot slots (see takeVsyncSnapshot). Guarded by m_markMutex except
        // the VRAM bytes, which only the GS thread writes, and only into a slot nobody reads.
        struct MarkSlot
        {
            std::vector<uint8_t> vram;
            uint64_t regs[7]{};
            GSCpuBackend present;
            bool ready = false;   // present.Initialize done for the current vram buffer
            uint32_t readers = 0; // Present calls using this slot now
        };
        MarkSlot m_slots[3];
        int m_latestSlot = -1;
        std::condition_variable m_slotCv;
        uint64_t m_snapCount = 0;
        double m_snapCopySec = 0, m_snapLockSec = 0;
''')

# 2. Initialize/Reset forget the newest slot as they forget the old mark.
sub('''            m_vram = vram;
            m_vramSize = vramSize;
            m_hasMark = false;
        }''', '''            m_vram = vram;
            m_vramSize = vramSize;
            m_hasMark = false;
            m_latestSlot = -1;
        }''')
sub('''            publishTransfer();
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_hasMark = false;
        }''', '''            publishTransfer();
            std::lock_guard<std::mutex> lock(m_markMutex);
            m_hasMark = false;
            m_latestSlot = -1;
        }''')

# 3. Present: show the newest slot without holding m_markMutex while converting.
sub('''            if (markPresentEnabled())
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_hasMark)''', '''            if (markPresentEnabled() && snapSlots())
            {
                int slot = -1;
                GSPresentationRequest marked = request;
                {
                    std::lock_guard<std::mutex> lock(m_markMutex);
                    slot = m_latestSlot;
                    if (slot >= 0)
                    {
                        MarkSlot &s = m_slots[slot];
                        ++s.readers;
                        marked.pmode = s.regs[0];
                        marked.smode2 = s.regs[1];
                        marked.dispfb1 = s.regs[2];
                        marked.display1 = s.regs[3];
                        marked.dispfb2 = s.regs[4];
                        marked.display2 = s.regs[5];
                        marked.bgcolor = s.regs[6];
                        marked.refreshUnderLock = nullptr;
                        marked.refreshUser = nullptr;
                        if (!s.ready)
                        {
                            s.present.Initialize(s.vram.data(), static_cast<uint32_t>(s.vram.size()));
                            s.ready = true;
                        }
                    }
                }
                if (slot >= 0)
                {
                    PresentationFrame frame;
                    try
                    {
                        frame = m_slots[slot].present.Present(marked);
                    }
                    catch (...)
                    {
                        std::lock_guard<std::mutex> lock(m_markMutex);
                        --m_slots[slot].readers;
                        m_slotCv.notify_all();
                        throw;
                    }
                    {
                        std::lock_guard<std::mutex> lock(m_markMutex);
                        --m_slots[slot].readers;
                    }
                    m_slotCv.notify_all();
                    return frame;
                }
            }
            else if (markPresentEnabled())
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_hasMark)''')

# 4. takeVsyncSnapshot: fill a free slot, then publish it.
sub('''        void takeVsyncSnapshot(const Command &c)
        {
            if (!markPresentEnabled() || !m_cpu)
                return;
''', '''        static bool snapSlots()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_SLOTS");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-snap] VBlank snapshots: %s\\n",
                             enabled ? "3 buffers, the GS thread never waits for the window (PS2X_GS_SNAP_SLOTS=0 = one buffer)"
                                     : "one buffer (PS2X_GS_SNAP_SLOTS=0)");
                return enabled;
            }();
            return on;
        }
        static bool snapParallel()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_PAR");
                return !(v && v[0] == '0');
            }();
            return on;
        }

        static void copyVram(uint8_t *dst, const uint8_t *src, size_t size)
        {
            constexpr size_t kChunks = 16;
            if (!snapParallel() || size % (kChunks * 64u) != 0u)
            {
                std::memcpy(dst, src, size);
                return;
            }
            static const std::array<size_t, kChunks> chunks = []
            {
                std::array<size_t, kChunks> a{};
                for (size_t i = 0; i < kChunks; ++i)
                    a[i] = i;
                return a;
            }();
            const size_t part = size / kChunks;
            std::for_each(std::execution::par, chunks.begin(), chunks.end(),
                          [&](size_t i) { std::memcpy(dst + i * part, src + i * part, part); });
        }

        void takeVsyncSnapshotSlots(const Command &c)
        {
            const auto t0 = std::chrono::steady_clock::now();
            int target = -1;
            uint32_t size = 0;
            const uint8_t *vram = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_markMutex);
                if (!m_vram || m_vramSize == 0u)
                    return;
                size = m_vramSize;
                vram = m_vram;
                // Three slots, at most one newest and (normally) one being shown: one is free.
                m_slotCv.wait(lock, [&] {
                    for (int i = 0; i < 3; ++i)
                        if (i != m_latestSlot && m_slots[i].readers == 0u)
                            return true;
                    return false;
                });
                for (int i = 0; i < 3 && target < 0; ++i)
                    if (i != m_latestSlot && m_slots[i].readers == 0u)
                        target = i;
                MarkSlot &s = m_slots[target];
                if (s.vram.size() != size)
                {
                    s.vram.assign(size, 0u);
                    s.ready = false;
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            MarkSlot &s = m_slots[target];
            {
                std::lock_guard<std::mutex> rasterLock(m_cpu->RasterMutex());
                copyVram(s.vram.data(), vram, size);
            }
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(s.regs));
            const auto t2 = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(m_markMutex);
                if (m_vram && m_vramSize == size)
                {
                    m_latestSlot = target;
                    m_hasMark = true;
                }
            }
            ++m_snapCount;
            m_snapLockSec += std::chrono::duration<double>(t1 - t0).count();
            m_snapCopySec += std::chrono::duration<double>(t2 - t1).count();
        }

        void takeVsyncSnapshot(const Command &c)
        {
            if (!markPresentEnabled() || !m_cpu)
                return;
            if (snapSlots())
            {
                takeVsyncSnapshotSlots(c);
                return;
            }
            const auto t0 = std::chrono::steady_clock::now();
            struct Count
            {
                GSThreadedBackend *self;
                std::chrono::steady_clock::time_point t0;
                ~Count()
                {
                    ++self->m_snapCount;
                    self->m_snapCopySec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                }
            } count{this, t0};
''')

# 5. Stats.
sub('''                      << " batchwait=" << int(m_stats.idleSec * 1000) << " batchwork=" << int(m_stats.busySec * 1000) << std::endl;
            m_stats = {};''', '''                      << " batchwait=" << int(m_stats.idleSec * 1000) << " batchwork=" << int(m_stats.busySec * 1000)
                      << " snap=" << m_snapCount << "/" << int(m_snapCopySec * 1000) << "/" << int(m_snapLockSec * 1000) << std::endl;
            m_stats = {};
            m_snapCount = 0;
            m_snapCopySec = m_snapLockSec = 0;''')

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'GS_FRONTEND.cpp')
