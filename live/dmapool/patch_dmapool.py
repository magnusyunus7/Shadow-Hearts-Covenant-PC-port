# Writes this folder's PS2_MEMORY.cpp: claude-eetimer2's, but the byte buffers that carry DMA data
# from the game thread to the VIF1/VU1/GIF worker (MTVU) are reused instead of being allocated and
# freed for every transfer. Large blocks came straight from the OS each time (fresh pages: a page
# fault per 4 KB while the game thread copied the DMA chain, and a release on the worker), which cost
# the game thread ~10% in busy scenes. The bytes copied are the same. PS2X_DMA_POOL=0 = old code.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-eetimer2' / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:100], src.count(old))
    src = src.replace(old, new)


# 1. The pool, just before MtvuJob (same anonymous namespace).
sub('''    struct MtvuJob
    {''', '''    // claude-dmapool: free DMA byte buffers kept for reuse (capacity and committed pages kept).
    struct DmaBufPool
    {
        static constexpr size_t kMinKeep = 64u * 1024u;          // smaller ones: the heap handles them well
        static constexpr size_t kMaxKeepBytes = 96u * 1024u * 1024u;
        static constexpr size_t kMaxKeepCount = 32u;
        std::mutex mutex;
        std::vector<std::vector<uint8_t>> free;
        size_t keptBytes = 0;
        std::atomic<uint64_t> lastSize[3]{};

        static bool enabled()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_DMA_POOL");
                const bool e = !(v && v[0] == '0');
                std::fprintf(stderr, "[dma-pool] %s\\n", e ? "DMA buffers for the VU1/GIF worker are reused (PS2X_DMA_POOL=0 = off)"
                                                         : "off (PS2X_DMA_POOL=0)");
                return e;
            }();
            return on;
        }

        // An empty buffer with at least 'want' bytes of capacity when one is free.
        std::vector<uint8_t> take(size_t want)
        {
            std::vector<uint8_t> v;
            {
                std::lock_guard<std::mutex> lock(mutex);
                // Smallest that fits, else the largest (it grows once).
                size_t best = free.size();
                for (size_t i = 0; i < free.size(); ++i)
                {
                    const size_t c = free[i].capacity();
                    if (best == free.size())
                        best = i;
                    else
                    {
                        const size_t b = free[best].capacity();
                        const bool fits = c >= want, bestFits = b >= want;
                        if ((fits && (!bestFits || c < b)) || (!fits && !bestFits && c > b))
                            best = i;
                    }
                }
                if (best != free.size())
                {
                    v = std::move(free[best]);
                    free[best] = std::move(free.back());
                    free.pop_back();
                    keptBytes -= v.capacity();
                }
            }
            v.clear();
            if (v.capacity() < want)
                v.reserve(want);
            return v;
        }

        void give(std::vector<uint8_t> &&v)
        {
            const size_t c = v.capacity();
            if (c < kMinKeep)
                return;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (free.size() < kMaxKeepCount && keptBytes + c <= kMaxKeepBytes)
                {
                    keptBytes += c;
                    free.push_back(std::move(v));
                    return;
                }
            }
        }
    };
    DmaBufPool &dmaPool()
    {
        static DmaBufPool *pool = new DmaBufPool(); // never destroyed
        return *pool;
    }

    struct MtvuJob
    {''')

# 2. addCopy: copy into a reused buffer.
sub('''        void addCopy(MtvuOp op, const uint8_t *src, uint32_t size)
        {
            addData(op, std::vector<uint8_t>(src, src + size));
        }''', '''        void addCopy(MtvuOp op, const uint8_t *src, uint32_t size)
        {
            if (size >= DmaBufPool::kMinKeep && DmaBufPool::enabled())
            {
                std::vector<uint8_t> v = dmaPool().take(size);
                v.insert(v.end(), src, src + size);
                addData(op, std::move(v));
                return;
            }
            addData(op, std::vector<uint8_t>(src, src + size));
        }''')

# 3. The worker hands the buffers back once a job is done.
sub('''                    m_completed.store(job.seq, std::memory_order_release);
                    wakeWaiters = m_doneWaiters != 0u;
                }
                if (wakeWaiters)
                    m_doneCv.notify_all();
            }''', '''                    m_completed.store(job.seq, std::memory_order_release);
                    wakeWaiters = m_doneWaiters != 0u;
                }
                if (wakeWaiters)
                    m_doneCv.notify_all();
                if (DmaBufPool::enabled())
                    for (MtvuItem &item : job.items)
                        dmaPool().give(std::move(item.data));
            }''')

# 4. DMA chains (GIF/VIF1 with the worker running): build into a reused buffer sized like the last one.
sub('''                    std::vector<uint8_t> chainBuf;
''', '''                    std::vector<uint8_t> chainBuf;
                    const int poolChannel = channelBase == 0x1000A000u ? 0 : channelBase == 0x10009000u ? 1 : -1;
                    const bool pooled = poolChannel >= 0 && g_mtvuStarted.load(std::memory_order_acquire) && DmaBufPool::enabled();
                    if (pooled)
                    {
                        const uint64_t last = dmaPool().lastSize[poolChannel].load(std::memory_order_relaxed);
                        chainBuf = dmaPool().take(static_cast<size_t>(last + last / 8u + 4096u));
                    }
''')
sub('''                    if (!chainBuf.empty())
                    {
                        PendingTransfer pt;
                        pt.fromScratchpad = false;''', '''                    if (pooled)
                        dmaPool().lastSize[poolChannel].store(chainBuf.size(), std::memory_order_relaxed);
                    if (!chainBuf.empty())
                    {
                        PendingTransfer pt;
                        pt.fromScratchpad = false;''')

(here / 'PS2_MEMORY.cpp').write_text(src, encoding='utf-8')
print('wrote', here / 'PS2_MEMORY.cpp')
