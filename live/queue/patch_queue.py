"""patch_game.py: claude-heavy/GS_FRONTEND_edge.cpp -> GS_FRONTEND_game.cpp. Less work per draw on the GIF thread (PS2X_GS_FRONT_LEAN=0 = as before):
1 the counters of the start-up log lines stop once their lines are written (they were one locked add per vertex and per register write)
2 the queue is a list of blocks of 16 commands instead of a std::deque with one heap block per command (a cache miss each) and a new table per batch
3 a draw is built in its place in the queue instead of on the stack and copied"""
from pathlib import Path
import re
h=Path(__file__).resolve().parent; s=(h.parent/'claude-heavy'/'GS_FRONTEND_edge.cpp').read_bytes().decode('utf-8'); crlf='\r\n' in s; s=s.replace('\r\n','\n')
def rep(a,b,n=1):
    global s
    assert s.count(a)==n,(s.count(a),a[:80]); s=s.replace(a,b)
# 1 ------------------------------------------------------------------
rep('''    std::atomic<uint32_t> s_debugGifPacketCount{0};
''','''    // claude-swgame: PS2X_GS_FRONT_LEAN=0 = as before
    bool frontLeanOn()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GS_FRONT_LEAN");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-front] %s\\n", enabled ? "draws are built in the queue (PS2X_GS_FRONT_LEAN=0 = off)"
                                                            : "draws are copied into the queue (PS2X_GS_FRONT_LEAN=0)");
            return enabled;
        }();
        return on;
    }
    const bool g_frontLean = frontLeanOn();
    // Number of this log line, or a number past the limit once all of them are written: no locked add any more.
    inline uint32_t logIndex(std::atomic<uint32_t> &count, uint32_t limit)
    {
        if (g_frontLean && count.load(std::memory_order_relaxed) >= limit)
            return limit;
        return count.fetch_add(1u, std::memory_order_relaxed);
    }
    std::atomic<uint32_t> s_debugGifPacketCount{0};
''')
rep('s_debugGifPacketCount.fetch_add(1, std::memory_order_relaxed)','logIndex(s_debugGifPacketCount, 48u)')
rep('s_debugGsPackedVertexCount.fetch_add(1, std::memory_order_relaxed)','logIndex(s_debugGsPackedVertexCount, 64u)',4)
rep('s_debugGsRegisterCount.fetch_add(1, std::memory_order_relaxed)','logIndex(s_debugGsRegisterCount, 128u)')
rep('s_debugCopyRegCount.fetch_add(1u, std::memory_order_relaxed) < 64u','logIndex(s_debugCopyRegCount, 64u) < 64u')
rep('s_debugTexaWriteCount.fetch_add(1u, std::memory_order_relaxed)','logIndex(s_debugTexaWriteCount, 24u)')
rep('s_debugGsVertexKickCount.fetch_add(1, std::memory_order_relaxed)','logIndex(s_debugGsVertexKickCount, 96u)')
# 2 ------------------------------------------------------------------
a=s.index('        // claude-cmdpool: std::deque asks for one heap block per Command.'); e='        using CommandDeque = std::deque<Command, CommandAlloc<Command>>;\n'; b=s.index(e)+len(e); assert s.count(e)==1
s=s[:a]+'''        // claude-swgame: the queue is a list of blocks with room for 16 commands. (It was a std::deque: one heap block per command,
        // whose first bytes, a link to the next free one, were still in the cache of the thread that freed it: a cache miss
        // per draw on the GIF thread, and a new table of pointers for every batch.) The blocks are written on the GIF thread and
        // freed on another one; free ones are kept here (claude-cmdpool). PS2X_GS_FRONT_LEAN=0 = blocks of one command.
        class CommandDeque
        {
            struct Block
            {
                Block *next = nullptr;
                uint32_t count = 0u;
            };
            static constexpr size_t kHead = 64u;
            static constexpr uint32_t kRoom = 16u;
            static constexpr size_t kMaxFree = 65536u; // commands
            static_assert(alignof(Command) <= alignof(std::max_align_t) && sizeof(Block) <= kHead);
            static uint32_t room() { return g_frontLean ? kRoom : 1u; }
            static Command *items(Block *b) { return reinterpret_cast<Command *>(reinterpret_cast<unsigned char *>(b) + kHead); }
            struct Free
            {
                std::mutex mutex;
                std::vector<Block *> blocks;
            };
            static Free &freeBlocks()
            {
                static Free *f = new Free; // never freed: threads may end after it
                return *f;
            }
            static bool reuse()
            {
                static const bool e = []
                {
                    const char *v = std::getenv("PS2X_GS_CMD_POOL");
                    const bool enabled = !(v && v[0] == '0');
                    std::fprintf(stderr, "[gs-pool] drawing commands of %zu bytes, %u per block: %s\\n", sizeof(Command), room(),
                                 enabled ? "blocks are reused (PS2X_GS_CMD_POOL=0 = off)" : "a new heap block each (PS2X_GS_CMD_POOL=0)");
                    return enabled;
                }();
                return e;
            }
            static Block *take()
            {
                if (reuse())
                {
                    Free &f = freeBlocks();
                    std::lock_guard<std::mutex> lock(f.mutex);
                    if (!f.blocks.empty())
                    {
                        Block *b = f.blocks.back();
                        f.blocks.pop_back();
                        return ::new (static_cast<void *>(b)) Block;
                    }
                }
                return ::new (::operator new(kHead + room() * sizeof(Command))) Block;
            }

        public:
            CommandDeque() = default;
            CommandDeque(CommandDeque &&o) noexcept { swap(o); }
            CommandDeque &operator=(CommandDeque &&o) noexcept
            {
                if (this != &o)
                {
                    clear();
                    swap(o);
                }
                return *this;
            }
            CommandDeque(const CommandDeque &) = delete;
            CommandDeque &operator=(const CommandDeque &) = delete;
            ~CommandDeque() { clear(); }

            void swap(CommandDeque &o) noexcept
            {
                std::swap(m_first, o.m_first);
                std::swap(m_last, o.m_last);
                std::swap(m_size, o.m_size);
            }
            bool empty() const { return m_size == 0u; }
            size_t size() const { return m_size; }

            template <class... T>
            void emplace_back(T &&...c)
            {
                if (!m_last || m_last->count == room())
                {
                    Block *b = take();
                    (m_last ? m_last->next : m_first) = b;
                    m_last = b;
                }
                ::new (static_cast<void *>(items(m_last) + m_last->count)) Command(std::forward<T>(c)...);
                ++m_last->count;
                ++m_size;
            }

            void clear() noexcept
            {
                Block *b = m_first;
                m_first = m_last = nullptr;
                m_size = 0u;
                while (b)
                {
                    Block *some[32];
                    size_t n = 0u;
                    for (; b && n < 32u; b = b->next)
                    {
                        for (uint32_t i = 0u; i < b->count; ++i)
                            items(b)[i].~Command();
                        some[n++] = b;
                    }
                    size_t kept = 0u;
                    if (reuse())
                    {
                        Free &f = freeBlocks();
                        std::lock_guard<std::mutex> lock(f.mutex);
                        for (; kept < n && f.blocks.size() * room() < kMaxFree; ++kept)
                            f.blocks.push_back(some[kept]);
                    }
                    for (; kept < n; ++kept)
                        ::operator delete(some[kept]);
                }
            }

            struct iterator
            {
                Block *block;
                uint32_t at;
                Command &operator*() const { return items(block)[at]; }
                iterator &operator++()
                {
                    if (++at == block->count)
                    {
                        block = block->next;
                        at = 0u;
                    }
                    return *this;
                }
                bool operator==(const iterator &o) const { return block == o.block && at == o.at; }
            };
            iterator begin() const { return {m_first, 0u}; }
            iterator end() const { return {nullptr, 0u}; }

        private:
            Block *m_first = nullptr, *m_last = nullptr;
            size_t m_size = 0u;
        };
'''+s[b:]
# 3 ------------------------------------------------------------------
rep('''            explicit Command(const GSPrimitiveBatch &b) : batch(b) {}
''','''            explicit Command(const GSPrimitiveBatch &b) : batch(b) {}
            template <class Build, class After>
            Command(std::in_place_t, Build &build, After &after) : batch(build()) { after(batch); } // claude-swgame: built in place
''')
rep('''            pushWith(batch); // claude-swmisc: straight into the queue
        }
''','''            pushWith(batch); // claude-swmisc: straight into the queue
        }
        // claude-swgame: what build() returns is made in its place in the queue; after(batch) sees it there
        template <class Build, class After>
        void SubmitBuilt(Build build, After after)
        {
            pushWith(std::in_place, build, after);
        }
''')
rep('''        template <class T>
        void pushWith(T &&c)
''','''        template <class... T>
        void pushWith(T &&...c)
''')
rep('m_queue.emplace_back(std::forward<T>(c));','m_queue.emplace_back(std::forward<T>(c)...);')
rep('''        GSPrimitiveBatch batch = buildDrawBatch(needed);
        updatePreferredDisplaySourceForDraw(batch);
        m_backend->Submit(batch);
''','''        GSThreadedBackend *threaded = g_frontLean ? GSThreadedBackend::s_active.load(std::memory_order_relaxed) : nullptr;
        if (threaded && threaded == m_backend.get()) // claude-swgame
        {
            threaded->SubmitBuilt([this, needed] { return buildDrawBatch(needed); },
                                  [this](const GSPrimitiveBatch &batch) { updatePreferredDisplaySourceForDraw(batch); });
        }
        else
        {
            GSPrimitiveBatch batch = buildDrawBatch(needed);
            updatePreferredDisplaySourceForDraw(batch);
            m_backend->Submit(batch);
        }
''')
open(h/'GS_FRONTEND_game.cpp','wb').write((s.replace('\n','\r\n') if crlf else s).encode('utf-8'))
