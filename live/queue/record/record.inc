// ---- claude-swrec: recorder ---------------------------------------------------------------------
// PS2X_GS_RECORD=<file>: writes what the GS is given, with the time of each packet and the VBlank marks, for recbench.exe (off without it).
// PS2X_GS_RECORD_AT=<seconds since the program was started>, PS2X_GS_RECORD_SECS=<length, 6>. It starts at the first packet after a VBlank, and
// takes the state there: registers, palette, video memory (the one moment, with the end, where the drawing is waited for). A thread of its own
// writes the file; at most 128 MB wait for it. When that is not enough the recording ends there, with a line in the log.
extern "C" __declspec(dllimport) void *__stdcall CreateFileA(const char *, unsigned long, unsigned long, void *, unsigned long, unsigned long, void *);
extern "C" __declspec(dllimport) int __stdcall WriteFile(void *, const void *, unsigned long, unsigned long *, void *);
extern "C" __declspec(dllimport) int __stdcall CloseHandle(void *);
namespace
{
    int recordStage() // 0 = off, 1 = waiting for the time, 2 = the next packet starts it, 3 = on, 4 = the next packet ends it
    {
        const char *v = std::getenv("PS2X_GS_RECORD");
        return v && *v ? 1 : 0;
    }
    std::atomic<int> g_recStage{recordStage()};
    const std::chrono::steady_clock::time_point g_recProgramStart = std::chrono::steady_clock::now();

    class GSRecorder
    {
        using Clock = std::chrono::steady_clock;
        static constexpr size_t kChunk = 1u << 20, kMax = 128;
        struct Chunk
        {
            uint8_t *data;
            size_t used;
        };

    public:
        static GSRecorder &get()
        {
            static GSRecorder *const r = new GSRecorder; // never destroyed: other threads may still be using it at the end of the program
            return *r;
        }
        void packet(uint8_t kind, const uint8_t *data, uint32_t size, const void *state, size_t stateBytes, const uint8_t *vram, uint32_t vramBytes, GSRasterBackend &backend)
        {
            const auto now = Clock::now();
            std::lock_guard<std::mutex> lock(m_mutex);
            int stage = g_recStage.load(std::memory_order_relaxed);
            if (stage == 1 && m_at == 0.0)
                stage = 2;
            if (stage == 2)
            {
                // Not in the middle of an image: its position in the transfer is not in the state.
                if (size < 16u || ((loadLE64(data) >> 58) & 3u) >= 2u || !begin(state, stateBytes, vram, vramBytes, backend))
                    return;
                put(kind, 0u, m_t0, data, size);
                return;
            }
            if (stage == 4)
                finish(vram, vramBytes, backend);
            else if (stage == 3)
                put(kind, 0u, now, data, size);
        }
        void other(uint8_t kind, uint8_t reg, const void *a, uint32_t na, const void *b = nullptr, uint32_t nb = 0u)
        {
            const auto now = Clock::now();
            std::lock_guard<std::mutex> lock(m_mutex);
            if (g_recStage.load(std::memory_order_relaxed) == 3)
                put(kind, reg, now, a, na, b, nb);
        }
        void vsync(const uint64_t regs[7])
        {
            const auto now = Clock::now();
            std::lock_guard<std::mutex> lock(m_mutex);
            const int stage = g_recStage.load(std::memory_order_relaxed);
            if (stage == 1 && m_at >= 0.0 && std::chrono::duration<double>(now - g_recProgramStart).count() >= m_at)
                g_recStage.store(2, std::memory_order_relaxed);
            else if (stage == 3)
            {
                put(gsrec::Vsync, 0u, now, regs, 56u);
                ++m_marks;
                if (std::chrono::duration<double>(now - m_t0).count() >= m_secs && g_recStage.load(std::memory_order_relaxed) == 3)
                    g_recStage.store(4, std::memory_order_relaxed);
            }
        }
        void startNow() // tests: PS2X_GS_RECORD_AT=-1 waits for this
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (g_recStage.load(std::memory_order_relaxed) == 1)
                g_recStage.store(2, std::memory_order_relaxed);
        }
        bool busy()
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            return m_writing;
        }

    private:
        static double number(const char *name, double def)
        {
            const char *v = std::getenv(name);
            return v && *v ? std::atof(v) : def;
        }
        GSRecorder() : m_at(number("PS2X_GS_RECORD_AT", 0.0)), m_secs(number("PS2X_GS_RECORD_SECS", 6.0)), m_path(std::getenv("PS2X_GS_RECORD"))
        {
            std::fprintf(stderr, "[gs-rec] will record %.1f s from second %.1f to %s\n", m_secs, m_at, m_path.c_str());
        }

        bool begin(const void *state, size_t stateBytes, const uint8_t *vram, uint32_t vramBytes, GSRasterBackend &backend)
        {
            GSThreadedBackend *const threaded = GSThreadedBackend::s_active.load(std::memory_order_acquire);
            if (!vram || threaded != &backend)
            {
                std::fprintf(stderr, "[gs-rec] not possible without the GS thread (PS2X_GS_THREAD=0)\n");
                g_recStage.store(0, std::memory_order_relaxed);
                return false;
            }
            const auto a = m_t0 = Clock::now();
            backend.Sync(GSSyncReason::DebugReadback);
            gsrec::Head h{};
            std::memcpy(h.magic, "GSREC1", 6u);
            h.headBytes = sizeof(h);
            h.stateBytes = static_cast<uint32_t>(stateBytes);
            h.vramBytes = vramBytes;
            h.gsBytes = sizeof(GS);
            std::array<uint16_t, 512> clut{};
            threaded->recordState(clut, h.cbp);
            std::copy(clut.begin(), clut.end(), std::begin(h.clut));
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                m_writing = true;
            }
            std::thread([this] { writer(); }).detach();
            if (!room(sizeof(h) + stateBytes + vramBytes))
            {
                stop(2u);
                return false;
            }
            bytes(&h, sizeof(h));
            bytes(state, stateBytes);
            bytes(vram, vramBytes);
            m_t0 = Clock::now();
            std::fprintf(stderr, "[gs-rec] recording from second %.1f (state taken in %.1f ms)\n", std::chrono::duration<double>(m_t0 - g_recProgramStart).count(),
                         std::chrono::duration<double, std::milli>(m_t0 - a).count());
            g_recStage.store(3, std::memory_order_relaxed);
            return true;
        }
        void finish(const uint8_t *vram, uint32_t vramBytes, GSRasterBackend &backend)
        {
            backend.Sync(GSSyncReason::DebugReadback);
            put(gsrec::End, 0u, Clock::now(), vram, vramBytes);
            if (g_recStage.load(std::memory_order_relaxed) != 0)
                close("complete");
        }
        // Whole records only, so the file can be read up to where it ends.
        void put(uint8_t kind, uint8_t reg, Clock::time_point at, const void *a, uint32_t na, const void *b = nullptr, uint32_t nb = 0u)
        {
            if (!room(sizeof(gsrec::Rec) + size_t{na} + nb))
            {
                stop(m_failed.load(std::memory_order_relaxed) ? 2u : 1u);
                return;
            }
            const gsrec::Rec r{gsrec::kRec, kind, reg, 0u, na + nb, 0u, std::chrono::duration_cast<std::chrono::nanoseconds>(at - m_t0).count()};
            bytes(&r, sizeof(r));
            bytes(a, na);
            bytes(b, nb);
            ++m_records;
        }
        void stop(uint32_t why)
        {
            const gsrec::Rec r{gsrec::kRec, gsrec::End, 0u, 0u, 0u, why, std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - m_t0).count()};
            bytes(&r, sizeof(r)); // room() keeps one chunk back for it
            close(why == 1u ? "STOPPED EARLY, the disk could not keep up or memory ran out" : "STOPPED EARLY, the file could not be written");
        }
        void close(const char *how)
        {
            g_recStage.store(0, std::memory_order_relaxed);
            std::fprintf(stderr, "[gs-rec] %s: %.2f s, %llu records, %llu VBlanks, %.1f MB, at most %zu MB waited for the disk\n", how,
                         std::chrono::duration<double>(Clock::now() - m_t0).count(), static_cast<unsigned long long>(m_records), static_cast<unsigned long long>(m_marks),
                         static_cast<double>(m_total) / 1e6, m_peak);
            std::lock_guard<std::mutex> lock(m_queueMutex);
            if (m_cur.data)
                m_queue.push_back(m_cur);
            m_cur = {};
            m_last = true;
            m_queueCv.notify_one();
        }
        bool room(size_t bytes)
        {
            if (m_failed.load(std::memory_order_relaxed))
                return false;
            const size_t left = m_cur.data ? kChunk - m_cur.used : 0u;
            if (bytes <= left)
                return true;
            const size_t need = (bytes - left + kChunk - 1u) / kChunk;
            std::lock_guard<std::mutex> lock(m_queueMutex);
            while (m_free.size() < need + 1u && m_made < kMax)
            {
                uint8_t *const p = static_cast<uint8_t *>(_aligned_malloc(kChunk, 4096u));
                if (!p)
                    break;
                m_free.push_back(p);
                ++m_made;
            }
            return m_free.size() >= need + 1u;
        }
        void bytes(const void *from, size_t n)
        {
            const uint8_t *p = static_cast<const uint8_t *>(from);
            m_total += n;
            while (n != 0u)
            {
                if (!m_cur.data && !take())
                    return; // no memory at all: the file ends here
                const size_t k = std::min(n, kChunk - m_cur.used);
                std::memcpy(m_cur.data + m_cur.used, p, k);
                m_cur.used += k;
                p += k;
                n -= k;
                if (m_cur.used == kChunk)
                {
                    std::lock_guard<std::mutex> lock(m_queueMutex);
                    m_queue.push_back(m_cur);
                    m_cur = {};
                    m_peak = std::max(m_peak, m_queue.size());
                    m_queueCv.notify_one();
                }
            }
        }
        bool take() // room() has seen to it that there is one
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            if (m_free.empty())
                return false;
            m_cur = {m_free.back(), 0u};
            m_free.pop_back();
            return true;
        }
        void writer()
        {
            SetThreadDescription(GetCurrentThread(), L"GSRecorder");
            // Straight to the disk: through the file cache the recording would push the game's memory out.
            void *const file = CreateFileA(m_path.c_str(), 0x40000000ul, 1ul, nullptr, 2ul, 0x20000000ul, nullptr); // GENERIC_WRITE, CREATE_ALWAYS, FILE_FLAG_NO_BUFFERING
            const int slow = static_cast<int>(number("PS2X_GS_RECORD_SLOW_MS", 0.0)); // test: a slow disk, so long per MB
            bool ok = file != reinterpret_cast<void *>(~uintptr_t{0});
            if (!ok)
            {
                std::fprintf(stderr, "[gs-rec] cannot create %s\n", m_path.c_str());
                m_failed.store(true, std::memory_order_relaxed);
            }
            for (;;)
            {
                Chunk c{};
                {
                    std::unique_lock<std::mutex> lock(m_queueMutex);
                    m_queueCv.wait(lock, [this] { return m_last || !m_queue.empty(); });
                    if (m_queue.empty())
                        break;
                    c = m_queue.front();
                }
                const size_t whole = (c.used + 4095u) & ~size_t{4095u}; // only the last one is not full
                std::memset(c.data + c.used, 0, whole - c.used);
                unsigned long done = 0;
                if (slow > 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(slow));
                if (ok && (!WriteFile(file, c.data, static_cast<unsigned long>(whole), &done, nullptr) || done != whole))
                {
                    ok = false;
                    m_failed.store(true, std::memory_order_relaxed);
                    std::fprintf(stderr, "[gs-rec] writing failed (disk full?)\n");
                }
                std::lock_guard<std::mutex> lock(m_queueMutex);
                m_queue.pop_front(); // counted as waiting until it is written
                m_free.push_back(c.data);
            }
            if (file != reinterpret_cast<void *>(~uintptr_t{0}))
                CloseHandle(file);
            std::lock_guard<std::mutex> lock(m_queueMutex);
            for (uint8_t *p : m_free)
                _aligned_free(p);
            m_free.clear();
            m_writing = false;
            std::fprintf(stderr, "[gs-rec] %s\n", ok ? "file written" : "FILE NOT COMPLETE");
        }

        const double m_at, m_secs;
        const std::string m_path;
        std::mutex m_mutex; // everything the game's threads use; m_queueMutex: what the writer uses too
        Clock::time_point m_t0{};
        Chunk m_cur{};
        uint64_t m_records = 0, m_marks = 0, m_total = 0;
        size_t m_peak = 0;
        std::atomic<bool> m_failed{false};
        std::mutex m_queueMutex;
        std::condition_variable m_queueCv;
        std::deque<Chunk> m_queue;
        std::vector<uint8_t *> m_free;
        size_t m_made = 0;
        bool m_last = false, m_writing = false;
    };
}
void ps2x_gsRecordNow()
{
    if (g_recStage.load(std::memory_order_relaxed) != 0)
        GSRecorder::get().startNow();
}
bool ps2x_gsRecordBusy() { return g_recStage.load(std::memory_order_relaxed) >= 2 || (g_recStage.load(std::memory_order_relaxed) == 0 && recordStage() != 0 && GSRecorder::get().busy()); }

