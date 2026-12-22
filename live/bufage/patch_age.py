"""patch_age.py: claude-prio\\PS2_MEMORY.cpp -> PS2_MEMORY.cpp here: DMA buffers kept for reuse that nobody took for a while are given back.

The pool hands out the smallest buffer that fits the size of the last transfer on that channel. After a small transfer a large one gets a
small buffer, which then grows by half again and again, so over time every buffer in the pool becomes large, up to 96 MB, and none was ever
given back. Now each kept buffer has the time it was put back; every 2 s the ones unused for PS2X_DMA_POOL_AGE seconds (30; 0 = never,
as before) are freed, outside the lock."""
from pathlib import Path
here = Path(__file__).resolve().parent
s = (here.parent / 'claude-prio' / 'PS2_MEMORY.cpp').read_text(encoding='utf-8')
def r(a, b):
    global s
    assert s.count(a) == 1, (s.count(a), a); s = s.replace(a, b)
r('''        std::vector<std::vector<uint8_t>> free;
        size_t keptBytes = 0;
''', '''        std::vector<std::vector<uint8_t>> free;
        std::vector<std::chrono::steady_clock::time_point> since; // claude-bufage: when free[i] was put back
        std::chrono::steady_clock::time_point lastSweep{};
        size_t keptBytes = 0;
        uint64_t aged = 0, agedBytes = 0;

        static int maxAge()
        {
            static const int age = []
            {
                const char *v = std::getenv("PS2X_DMA_POOL_AGE");
                const int a = v && *v ? std::max(0, std::atoi(v)) : 30;
                if (a > 0)
                    std::fprintf(stderr, "[dma-pool] buffers unused for %d s are given back (PS2X_DMA_POOL_AGE=0 = never)\\n", a);
                else
                    std::fprintf(stderr, "[dma-pool] unused buffers are kept (PS2X_DMA_POOL_AGE=0)\\n");
                return a;
            }();
            return age;
        }
''')
r('''                    v = std::move(free[best]);
                    free[best] = std::move(free.back());
                    free.pop_back();
''', '''                    v = std::move(free[best]);
                    free[best] = std::move(free.back());
                    free.pop_back();
                    since[best] = since.back();
                    since.pop_back();
''')
r('''            if (c < kMinKeep)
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
''', '''            if (c < kMinKeep)
                return;
            std::vector<std::vector<uint8_t>> old; // claude-bufage: freed after the lock
            const int age = maxAge();
            const auto now = std::chrono::steady_clock::now();
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (age > 0 && now - lastSweep >= std::chrono::seconds(2))
                {
                    lastSweep = now;
                    for (size_t i = free.size(); i-- > 0u;)
                        if (now - since[i] >= std::chrono::seconds(age))
                        {
                            const size_t b = free[i].capacity();
                            keptBytes -= b;
                            ++aged;
                            agedBytes += b;
                            old.push_back(std::move(free[i]));
                            free[i] = std::move(free.back());
                            free.pop_back();
                            since[i] = since.back();
                            since.pop_back();
                        }
                    if (!old.empty())
                        std::fprintf(stderr, "[dma-pool] gave back %zu unused buffers; so far %llu, %.1f MB; kept %zu, %.1f MB\\n", old.size(),
                                     static_cast<unsigned long long>(aged), agedBytes / 1048576.0, free.size(), keptBytes / 1048576.0);
                }
                if (free.size() < kMaxKeepCount && keptBytes + c <= kMaxKeepBytes)
                {
                    keptBytes += c;
                    free.push_back(std::move(v));
                    since.push_back(now);
                    return;
                }
            }
''')
(here / 'PS2_MEMORY.cpp').write_text(s, encoding='utf-8'); print('patched')
