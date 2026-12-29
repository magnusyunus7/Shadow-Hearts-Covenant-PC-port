"""GS_FRONTEND_misc.cpp from claude-wake/GS_FRONTEND_show.cpp (read as it is, or argv[1]):
 1. PS2X_GS_IDLE_WAIT=0 off: the GS thread out of commands sleeps until more arrive or its draws are done, instead of asking for up to 0.5 ms;
    waits for the helpers wake it once, at the end, and with a full ring it waits for 4 free slots instead of one (only with PS2X_GS_RING_WAIT=1, no gain in the game).
 2. PS2X_GS_PRESENT_SIMD=0 off: the shown picture (one display circuit, 32/24-bit) converted 8 pixels at a time; an unchanged one is not copied again.
 3. A draw goes into the queue with one copy instead of two (no switch: same data)."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; src=Path(sys.argv[1]) if len(sys.argv)>1 else h.parent/'claude-wake'/'GS_FRONTEND_show.cpp'
s=src.read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
# --- 1. waits
sub("""        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
""","""        // claude-swmisc: PS2X_GS_IDLE_WAIT=0 = the GS thread polls when it is out of commands, and waits strip by strip.
        static bool idleWaitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_IDLE_WAIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-idle] the GS thread %s\\n",
                             enabled ? "sleeps when it has nothing to do" : "polls when it is out of commands (PS2X_GS_IDLE_WAIT=0)");
                return enabled;
            }();
            return on;
        }
        // PS2X_GS_RING_WAIT=1: the waits for a free ring slot and for all draws too (off: no gain in the game).
        static bool ringWaitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_RING_WAIT");
                return idleWaitOn() && v && v[0] == '1';
            }();
            return on;
        }
        // Times the GS thread asks before it sleeps when out of commands (PS2X_GS_IDLE_SPIN, 64 pauses each).
        static int idleSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_IDLE_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 0;
            }();
            return n;
        }
        // Looks at the helpers before sleeping (PS2X_GS_FENCE_SPIN, 32 pauses each).
        static int fenceSpin()
        {
            static const int n = []
            {
                const char *v = std::getenv("PS2X_GS_FENCE_SPIN");
                return v && *v ? std::max(0, std::atoi(v)) : 8;
            }();
            return n;
        }
        // Has every strip finished the first 'target' runs? The first one that has not ends the search.
        bool allDone(uint64_t target) const
        {
            for (uint32_t s = 0; s < kStrips; ++s)
                if (m_stripDone[s].load(std::memory_order_seq_cst) < target)
                    return false;
            return true;
        }
        // GS thread: sleeps until they have; with orQueue also until there are commands again or the thread is to stop.
        // The helper that finishes the last strip sees m_doneWant, or this thread sees the strip finished (both seq_cst).
        void sleepDone(uint64_t target, bool orQueue)
        {
            m_doneWant.store(target, std::memory_order_seq_cst);
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_workCv.wait(lock, [&] { return (orQueue && (m_stop || !m_queue.empty())) || allDone(target); });
            }
            m_doneWant.store(~uint64_t{0}, std::memory_order_seq_cst);
        }
        // Free slots a full ring is left with before the GS thread goes on (PS2X_GS_RING_FREE).
        static uint64_t ringFree()
        {
            static const uint64_t n = []
            {
                const char *v = std::getenv("PS2X_GS_RING_FREE");
                return static_cast<uint64_t>(v && *v ? std::clamp(std::atoi(v), 1, 32) : 4);
            }();
            return n;
        }
        // The next ring slot is free. A full ring: until ringFree() are, the helpers have the other runs to go on with.
        void waitSlot(uint64_t index)
        {
            const uint64_t need = index - kRingSize + 1u;
            if (!ringWaitOn())
                waitDone(need);
            else if (!allDone(need))
                waitDone(need + ringFree() - 1u);
        }

        // Waits until every strip has finished the first 'target' posted runs.
        void waitDone(uint64_t target)
        {
""")
sub("""                    ++m_stats.stolenStrips;
                }
            }
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                uint64_t v = m_stripDone[s].load(std::memory_order_acquire);
""","""                    ++m_stats.stolenStrips;
                }
            }
            if (ringWaitOn())
            {
                for (int spin = 0; spin < fenceSpin(); ++spin)
                {
                    if (allDone(target))
                        return;
                    for (int i = 0; i < 32; ++i)
                        _mm_pause();
                }
                sleepDone(target, false);
                return;
            }
            for (uint32_t s = 0; s < kStrips; ++s)
            {
                uint64_t v = m_stripDone[s].load(std::memory_order_acquire);
""")
sub("""                if (m_fenceWaiting.load(std::memory_order_seq_cst))
                    m_stripDone[s].notify_all();
""","""                if (m_fenceWaiting.load(std::memory_order_seq_cst))
                    m_stripDone[s].notify_all();
                // claude-swmisc: the last strip of what the GS thread sleeps for wakes it (sleepDone).
                const uint64_t want = m_doneWant.load(std::memory_order_seq_cst);
                if (r >= want && r - 1u < want && allDone(want))
                {
                    {
                        std::lock_guard<std::mutex> lock(m_mutex); // it is asleep now, or has yet to look
                    }
                    m_workCv.notify_one();
                }
""")
sub("                waitDone(index - kRingSize + 1u);\n                m_stats.ringSec","                waitSlot(index);\n                m_stats.ringSec")
sub("                waitDone(index - kRingSize + 1u); // the slot's previous run is finished\n","                waitSlot(index); // the slot's previous run is finished\n")
sub("        std::atomic<bool> m_fenceWaiting{false};\n","        std::atomic<bool> m_fenceWaiting{false};\n        alignas(64) std::atomic<uint64_t> m_doneWant{~uint64_t{0}}; // claude-swmisc: runs the GS thread sleeps for\n")
sub("""                    for (int spin = 0; !retired.empty(); ++spin)
                    {
                        bool queued;
""","""                    // claude-swmisc: when stopping with draws left, the fence after the loop waits for them.
                    if (idleWaitOn() && !retired.empty())
                    {
                        for (int spin = idleSpin(); spin > 0 && !allDone(end); --spin)
                        {
                            for (int i = 0; i < 64; ++i)
                                _mm_pause();
                            std::lock_guard<std::mutex> lock(m_mutex);
                            if (!m_queue.empty())
                                break;
                        }
                        sleepDone(end, true);
                        reapDone();
                    }
                    for (int spin = 0; !idleWaitOn() && !retired.empty(); ++spin)
                    {
                        bool queued;
""")
# --- 3. one copy per draw
sub("""            Command c;
            c.kind = Kind::Submit;
            c.batch = batch;
            push(std::move(c));
""","""            pushWith(batch); // claude-swmisc: straight into the queue
""")
sub("""        void push(Command &&c)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
""","""        void push(Command &&c)
        {
            pushWith(std::move(c));
        }
        template <class T>
        void pushWith(T &&c)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
""")
sub("            m_queue.push_back(std::move(c));\n            ++m_submitted;\n","            m_queue.emplace_back(std::forward<T>(c));\n            ++m_submitted;\n")
sub("""        struct Command
        {
            Kind kind = Kind::Submit;
            GSPrimitiveBatch batch{};
""","""        struct Command
        {
            Command() = default;
            explicit Command(const GSPrimitiveBatch &b) : batch(b) {}
            Kind kind = Kind::Submit;
            GSPrimitiveBatch batch{};
""")
# --- 2. the shown picture
sub("""        PresentationFrame Present(const GSPresentationRequest &request) override
        {
            // Show VRAM""","""        // claude-swmisc: what GSCpuBackend::PresentFromLocalMemory does for one display circuit with a 32- or 24-bit buffer,
        // 8 pixels at a time. False = anything else, nothing done.
        static bool presentSimdOn()
        {
            static const bool on = []
            {
                const auto is = [](const char *name, char c) { const char *v = std::getenv(name); return v && v[0] == c; };
                const bool enabled = !is("PS2X_GS_PRESENT_SIMD", '0') && !is("PS2X_GS_PRESENT_FAST", '0') && !is("PS2X_PRESENT_FIELDS", '1') &&
                                     !is("PS2X_BLACK_FALLBACK", '1');
                std::fprintf(stderr, "[gs-present] shown picture %s\\n",
                             enabled ? "converted 8 pixels at a time" : "converted by the CPU backend (PS2X_GS_PRESENT_SIMD=0)");
                return enabled;
            }();
            return on;
        }
        static bool presentSimdCheck() // PS2X_GS_PRESENT_SIMD=2
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_PRESENT_SIMD");
                return v && v[0] == '2';
            }();
            return on;
        }
        static bool presentSimd(const std::vector<uint8_t> &vram, const GSPresentationRequest &r, PresentationFrame &out)
        {
            if (!presentSimdOn() || r.hasPreferredSource || vram.size() != 4u * 1024u * 1024u)
                return false;
            const auto setUp = [](uint64_t fb, uint64_t display)
            { return ((fb >> 9) & 0x3Fu) != 0u || ((display >> 32) & 0xFFFu) != 0u || ((display >> 44) & 0x7FFu) != 0u || ((display >> 23) & 0xFu) != 0u; };
            const bool one = (r.pmode & 1u) != 0u && setUp(r.dispfb1, r.display1), two = (r.pmode & 2u) != 0u && setUp(r.dispfb2, r.display2);
            if (one == two)
                return false;
            const uint64_t fb = one ? r.dispfb1 : r.dispfb2, display = one ? r.display1 : r.display2;
            const uint32_t fbp = static_cast<uint32_t>(fb & 0x1FFu), psm = static_cast<uint32_t>((fb >> 15) & 0x1Fu);
            const uint32_t fbwReg = static_cast<uint32_t>((fb >> 9) & 0x3Fu), fbw = fbwReg != 0u ? fbwReg : kHostFrameWidth / 64u;
            const uint32_t x0 = static_cast<uint32_t>((fb >> 32) & 0x7FFu), y0 = static_cast<uint32_t>((fb >> 43) & 0x7FFu);
            uint32_t width = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / (static_cast<uint32_t>((display >> 23) & 0xFu) + 1u);
            uint32_t height = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
            if (psm > 1u || (x0 & 7u) != 0u || width < 64u || height < 64u)
                return false;
            constexpr uint32_t kRows = 512u; // kHostFrameHeight of the CPU backend
            width = std::min(width, kHostFrameWidth);
            height = std::min(height, kRows);
            constexpr size_t stride = kHostFrameWidth * 4u, total = stride * kRows;
            thread_local std::vector<uint8_t> none;
            out.pixels.swap(presentSpare());
            if (out.pixels.size() != total)
                out.pixels.assign(total, 0u);
            const __m256i opaque = _mm256_set1_epi32(static_cast<int>(0xFF000000u));
            for (uint32_t y = 0; y < height; ++y)
            {
                uint8_t *dst = out.pixels.data() + y * stride;
                const uint32_t sy = y0 + y;
                for (uint32_t x = 0; x < width; x += 8u)
                {
                    // One row of an 8x8 block: the lower or upper halves of the four 16-byte parts of a 64-byte column.
                    const uint32_t at = GSPSMCT32::addrPSMCT32(fbp << 5u, fbw, x0 + x, sy & ~1u) & 0x3FFFFFu;
                    const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(vram.data() + at));
                    const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(vram.data() + at + 32u));
                    const __m256i q = (sy & 1u) != 0u ? _mm256_unpackhi_epi64(a, b) : _mm256_unpacklo_epi64(a, b);
                    const __m256i p = _mm256_or_si256(_mm256_permute4x64_epi64(q, _MM_SHUFFLE(3, 1, 2, 0)), opaque);
                    if (width - x >= 8u)
                        _mm256_storeu_si256(reinterpret_cast<__m256i *>(dst + x * 4u), p);
                    else
                    {
                        alignas(32) uint8_t last[32];
                        _mm256_store_si256(reinterpret_cast<__m256i *>(last), p);
                        std::memcpy(dst + x * 4u, last, (width - x) * 4u);
                    }
                }
                std::memset(dst + width * 4u, 0, (kHostFrameWidth - width) * 4u);
            }
            std::memset(out.pixels.data() + height * stride, 0, (kRows - height) * stride);
            _mm256_zeroupper();
            out.width = width;
            out.height = height;
            out.displayFbp = out.sourceFbp = fbp;
            out.usedPreferred = false;
            return true;
        }

        PresentationFrame Present(const GSPresentationRequest &request) override
        {
            // Show VRAM""")
sub("            thread_local std::vector<uint8_t> none;\n","")
sub("""                        frame = m_slots[slot].present.Present(marked);
""","""                        if (!presentSimd(m_slots[slot].vram, marked, frame))
                            frame = m_slots[slot].present.Present(marked);
                        else if (presentSimdCheck())
                        {
                            static uint64_t compared = 0, differ = 0;
                            const PresentationFrame old = m_slots[slot].present.Present(marked);
                            ++compared;
                            if (old.pixels != frame.pixels || old.width != frame.width || old.height != frame.height || old.displayFbp != frame.displayFbp ||
                                old.sourceFbp != frame.sourceFbp || old.usedPreferred != frame.usedPreferred)
                                ++differ;
                            if (compared % 600u == 0u)
                                std::fprintf(stderr, "[gs-present] CHECK: %llu pictures converted both ways, %llu differ\\n", static_cast<unsigned long long>(compared),
                                             static_cast<unsigned long long>(differ));
                        }
""")
a="void GS::latchHostPresentationFrame()\n{\n"
sub(a,"""// claude-swmisc: the latched picture, for the window (written by the window thread; a reset only raises seq).
namespace
{
    struct LatchState
    {
        std::atomic<uint64_t> seq{0}; // goes up with every latched picture that differs from the one before, and when it is thrown away
        uint32_t width = 0, height = 0, displayFbp = 0, sourceFbp = 0;
        bool preferred = false;
    } g_latch;
}
uint64_t ps2x_gsLatchedPicture(uint32_t &width, uint32_t &height, uint32_t &displayFbp, uint32_t &sourceFbp, bool &preferred)
{
    width = g_latch.width;
    height = g_latch.height;
    displayFbp = g_latch.displayFbp;
    sourceFbp = g_latch.sourceFbp;
    preferred = g_latch.preferred;
    return g_latch.seq.load(std::memory_order_acquire);
}

"""+a)
sub("""        std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
        m_hostPresentationFrame.swap(frame.pixels); // claude-cmdpool: the old one is used again
""","""        std::lock_guard<std::mutex> presentationLock(m_presentationMutex);
        // claude-swmisc
        const bool same = g_latch.seq != 0u && hasFrame && m_hasHostPresentationFrame && m_hostPresentationWidth == width && m_hostPresentationHeight == height &&
                          m_hostPresentationFrame.size() == frame.pixels.size() &&
                          std::memcmp(m_hostPresentationFrame.data(), frame.pixels.data(), std::min<size_t>(frame.pixels.size(), size_t{height} * kHostFrameWidth * 4u)) == 0;
        g_latch.seq += same ? 0u : 1u;
        g_latch.width = width;
        g_latch.height = height;
        g_latch.displayFbp = displayFbp;
        g_latch.sourceFbp = sourceFbp;
        g_latch.preferred = usedPreferred;
        m_hostPresentationFrame.swap(frame.pixels); // claude-cmdpool: the old one is used again
""")
sub("    ps2x_gsGiveFrame(std::move(frame.pixels));\n","""    if (presentSpare().empty())
        presentSpare().swap(frame.pixels); // claude-swmisc
    else
        ps2x_gsGiveFrame(std::move(frame.pixels));
""")
sub("#include <smmintrin.h>\n#ifdef LEAN_AB\n","""#include <smmintrin.h>
// claude-swmisc
#include <immintrin.h>
#include "runtime/gs/ps2_gs_psmct32.h"
static std::vector<uint8_t> &presentSpare()
{
    thread_local std::vector<uint8_t> v; // the window thread's: the buffer of a picture no longer shown
    return v;
}
#ifdef LEAN_AB
""")
# the picture is thrown away (reset, no backend): never "the same" afterwards
sub("""            m_hostPresentationFrame.clear();
            m_hasHostPresentationFrame = false;
""","""            m_hostPresentationFrame.clear();
            ++g_latch.seq; // claude-swmisc
            m_hasHostPresentationFrame = false;
""")
sub("""        m_hostPresentationFrame.clear();
        m_hostPresentationWidth = 0u;
""","""        m_hostPresentationFrame.clear();
        ps2x_gsLatchDropped(); // claude-swmisc
        m_hostPresentationWidth = 0u;
""")
sub('#include <smmintrin.h>\n// claude-swmisc\n','#include <smmintrin.h>\n// claude-swmisc\nvoid ps2x_gsLatchDropped();\n')
sub('uint64_t ps2x_gsLatchedPicture(uint32_t &width','void ps2x_gsLatchDropped() { ++g_latch.seq; }\nuint64_t ps2x_gsLatchedPicture(uint32_t &width')
(h/'GS_FRONTEND_misc.cpp').write_text(s,encoding='utf-8')
