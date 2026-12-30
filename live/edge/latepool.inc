    // claude-swupload: the same work as UploadPool, but the caller returns when all rows are written, not when all threads have woken and reported.
    // m_claim holds the job number and the count of chunks nobody has taken yet, in one word. A thread takes a chunk by counting that word down and reads what
    // the job is only afterwards: while a taken chunk is not done the caller cannot return, so the job, its source and its target are still there. A thread
    // that comes too late finds the count at 0 (or takes a chunk of the next job, whole and proper) and touches nothing else.
#ifndef LATE_TEST_POINT
#define LATE_TEST_POINT(n) ((void)0)
#endif
    class LateUploadPool
    {
    public:
        using RowFn = void (*)(const void *context, uint32_t row);
        static LateUploadPool &get()
        {
            static LateUploadPool *pool = new LateUploadPool(); // never destroyed (threads are detached)
            return *pool;
        }
        unsigned threads() const { return m_threads; }
        void run(uint32_t rows, RowFn fn, const void *context)
        {
            std::unique_lock<std::mutex> only(m_caller, std::try_to_lock);
            if (!only.owns_lock() || rows <= kChunk)
            {
                for (uint32_t r = 0; r < rows; ++r)
                    fn(context, r);
                return;
            }
            const uint32_t chunks = (rows + kChunk - 1u) / kChunk;
            m_fn = fn;
            m_context = context;
            m_rows = rows;
            m_chunks = chunks;
            m_done.store(0u, std::memory_order_relaxed);
#ifdef LATE_SABOTAGE
            const uint64_t job = 0; // without a number an old look at the word can fit a new job
#else
            const uint64_t job = (m_claim.load(std::memory_order_relaxed) >> kLeftBits) + 1u;
#endif
            m_claim.store((job << kLeftBits) | chunks, std::memory_order_release);
            m_start.fetch_add(1u, std::memory_order_release);
            m_start.notify_all();
            while (takeChunk())
            {
            }
            uint32_t done = m_done.load(std::memory_order_acquire);
            for (int spin = 0; done != chunks && spin < 2000; ++spin)
            {
                _mm_pause();
                done = m_done.load(std::memory_order_acquire);
            }
            while (done != chunks)
            {
                m_done.wait(done, std::memory_order_acquire);
                done = m_done.load(std::memory_order_acquire);
            }
        }

    private:
        static constexpr uint32_t kChunk = 8u;
        static constexpr unsigned kLeftBits = 24u;
        LateUploadPool()
        {
            const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
            m_threads = std::min(7u, hw - 1u);
            for (unsigned i = 0; i < m_threads; ++i)
                std::thread([this] { loop(); }).detach();
        }
        bool takeChunk()
        {
            uint64_t word = m_claim.load(std::memory_order_acquire);
            uint32_t left;
#ifdef LATE_SABOTAGE // for the test only: looks at the job before it has a chunk
            const RowFn fn = m_fn;
            const void *const context = m_context;
#endif
            do
            {
                left = static_cast<uint32_t>(word & ((uint64_t(1) << kLeftBits) - 1u));
                if (left == 0u)
                    return false;
                LATE_TEST_POINT(0);
            } while (!m_claim.compare_exchange_weak(word, word - 1u, std::memory_order_acquire, std::memory_order_acquire));
            LATE_TEST_POINT(1);
#ifndef LATE_SABOTAGE
            const RowFn fn = m_fn;
            const void *const context = m_context;
#endif
            const uint32_t chunks = m_chunks;
            const uint32_t first = (chunks - left) * kChunk;
            const uint32_t last = std::min(m_rows, first + kChunk);
            for (uint32_t r = first; r < last; ++r)
                fn(context, r);
            LATE_TEST_POINT(2);
            if (m_done.fetch_add(1u, std::memory_order_acq_rel) + 1u == chunks)
                m_done.notify_all();
            return true;
        }
        void loop()
        {
            for (;;)
            {
                const uint32_t start = m_start.load(std::memory_order_acquire);
                LATE_TEST_POINT(3);
                while (takeChunk())
                {
                }
                m_start.wait(start, std::memory_order_acquire);
            }
        }
        std::mutex m_caller; // two callers at once: the second writes its rows alone
        RowFn m_fn = nullptr;
        const void *m_context = nullptr;
        uint32_t m_rows = 0, m_chunks = 0;
        unsigned m_threads = 0;
        alignas(64) std::atomic<uint64_t> m_claim{0};
        alignas(64) std::atomic<uint32_t> m_done{0};
        alignas(64) std::atomic<uint32_t> m_start{0};
    };
    static const bool g_uploadLate = []
    {
        const char *v = std::getenv("PS2X_GS_UPLOAD_LATE");
        return !(v && v[0] == '0');
    }();

