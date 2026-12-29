"""GS_FRONTEND_show.cpp: patch_wake.py's version, which also lets the window thread wait for the next VBlank picture (claude-show)"""
from pathlib import Path
import subprocess,sys
h=Path(__file__).resolve().parent; subprocess.run([sys.executable,'-I',str(h/'patch_wake.py')],check=True); s=(h/'GS_FRONTEND_wake.cpp').read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""                    m_prevFb = fb;
                }
            }
            ++m_snapCount;
""","""                    m_prevFb = fb;
                }
            }
            m_slotCv.notify_all(); // claude-show: the window thread may wait for it
            ++m_snapCount;
""")
sub("""        uint32_t heldFlips()
        {
""","""        // claude-show: the number of the newest VBlank picture (0 = none yet, or no slots).
        uint64_t snapSeq()
        {
            std::lock_guard<std::mutex> lock(m_markMutex);
            return m_latestSlot >= 0 ? m_snapSeq : 0u;
        }
        void waitSnap(uint64_t after, uint32_t ms)
        {
            std::unique_lock<std::mutex> lock(m_markMutex);
            m_slotCv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return m_snapSeq != after || m_latestSlot < 0; });
        }
        uint32_t heldFlips()
        {
""")
sub("""uint32_t ps2x_gsHeldFlips()
{
""","""uint64_t ps2x_gsSnapSeq()
{
    GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire);
    return backend ? backend->snapSeq() : 0u;
}

void ps2x_gsWaitSnap(uint64_t after, uint32_t ms)
{
    if (GSThreadedBackend *backend = GSThreadedBackend::s_active.load(std::memory_order_acquire))
        backend->waitSnap(after, ms);
}

uint32_t ps2x_gsHeldFlips()
{
""")
(h/'GS_FRONTEND_show.cpp').write_text(s,encoding='utf-8')
# only the memory of the displayed buffers is copied for the window
s=(h/'GS_FRONTEND_show.cpp').read_text(encoding='utf-8')
sub("""        // rasterLock: false in the ring, where no draw or upload can overlap it.
        void takeVsyncSnapshotSlots(""","""        // claude-show: the pages (8 KB) the two display circuits can read, at most: first and count each.
        // False = copy everything (it would wrap, or PS2X_GS_SNAP_ALL=1).
        static bool displayPages(const uint64_t (&regs)[7], uint32_t totalPages, std::array<std::pair<uint32_t, uint32_t>, 2> &out)
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SNAP_ALL");
                const char *b = std::getenv("PS2X_BLACK_FALLBACK"); // reads other buffers too
                const bool r = !(v && v[0] == '1') && !(b && b[0] == '1');
                std::fprintf(stderr, "[gs-snap] copied for the window: %s\\n", r ? "the displayed buffers (PS2X_GS_SNAP_ALL=1 = all of VRAM)" : "all of VRAM");
                return r;
            }();
            out = {};
            if (!on)
                return false;
            for (uint32_t i = 0; i < 2u; ++i)
            {
                if (((regs[0] >> i) & 1u) == 0u) // PMODE.EN1, EN2
                    continue;
                const uint64_t fb = regs[2u + i * 2u], display = regs[3u + i * 2u];
                uint32_t fbw = static_cast<uint32_t>((fb >> 9) & 0x3Fu);
                fbw = fbw != 0u ? fbw : 10u;
                const uint32_t x0 = static_cast<uint32_t>((fb >> 32) & 0x7FFu), y0 = static_cast<uint32_t>((fb >> 43) & 0x7FFu);
                const uint32_t w = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / (static_cast<uint32_t>((display >> 23) & 0xFu) + 1u);
                uint32_t rows = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
                if (w < 64u || rows < 64u || rows > 512u)
                    rows = 512u; // as decodeDisplaySize
                // 32 rows to a page (16-bit pages have 64), and as far right as 640 pixels.
                const uint32_t count = fbw * ((y0 + rows + 31u) / 32u) + (x0 + 640u) / 64u + 1u;
                const uint32_t first = static_cast<uint32_t>(fb & 0x1FFu);
                if (first + count > totalPages)
                    return false;
                out[i] = {first, count};
            }
            return true;
        }

        // rasterLock: false in the ring, where no draw or upload can overlap it.
        void takeVsyncSnapshotSlots(""")
sub("""                copyVram(s.vram.data(), vram, size);
            }
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(s.regs));
""","""                std::array<std::pair<uint32_t, uint32_t>, 2> pages;
                s.whole = m_snapWhole.load(std::memory_order_relaxed) || !displayPages(c.regs, size / 8192u, pages);
                if (s.whole)
                    copyVram(s.vram.data(), vram, size);
                else
                {
                    if (pages[0].first == pages[1].first) // both circuits usually show the same buffer
                    {
                        pages[0].second = std::max(pages[0].second, pages[1].second);
                        pages[1].second = 0u;
                    }
                    for (const auto &[first, count] : pages)
                        if (count != 0u)
                            std::memcpy(s.vram.data() + first * 8192u, vram + first * 8192u, count * 8192u);
                }
            }
            std::copy(std::begin(c.regs), std::end(c.regs), std::begin(s.regs));
""")
sub("""                        marked.refreshUnderLock = nullptr;
                        marked.refreshUser = nullptr;
                        if (!s.ready)
""","""                        marked.refreshUnderLock = nullptr;
                        marked.refreshUser = nullptr;
                        if (marked.hasPreferredSource && !s.whole)
                        {
                            // It may lie outside the copied pages: the displayed buffer now, whole copies from here on.
                            marked.hasPreferredSource = false;
                            if (!m_snapWhole.exchange(true, std::memory_order_relaxed))
                                std::fprintf(stderr, "[gs-snap] a picture with another source: all of VRAM is copied from now on\\n");
                        }
                        if (!s.ready)
""")
sub("""            bool held = false; // a flip the window thread has not taken yet
        };
""","""            bool held = false; // a flip the window thread has not taken yet
            bool whole = true; // claude-show: all of VRAM, not only the displayed buffers
        };
        std::atomic<bool> m_snapWhole{false};
""")
(h/'GS_FRONTEND_show.cpp').write_text(s,encoding='utf-8')
