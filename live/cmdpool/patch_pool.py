"""patch_pool.py: GS_FRONTEND.cpp and GS_CPU_BACKEND.cpp (from claude-presfast) that reuse memory instead of asking Windows for it again.
1. The shown picture: every frame got a new 640x512x4 buffer, 320 pages that Windows had to clear and map (19,000 page faults/s). The
   buffer of the picture before the last is used again. PS2X_GS_FRAME_REUSE=0: as before.
2. The drawing queue: this compiler's std::deque puts each queued command in a heap block of its own, allocated on the GIF thread and
   freed on another one. The blocks go round in a pool, handed over 64 at a time. PS2X_GS_CMD_POOL=0: as before.
3. The debug history: an entry with the whole drawing state for every draw and register write, read only by the debug panel and one
   fault log. Off unless PS2X_GS_DEBUG_HISTORY=1.
With -DCMDPOOL_AB (test build) all three are off while the file ab-off.txt exists in the current folder."""
from pathlib import Path
here = Path(__file__).resolve().parent; work = here.parent

def patch(name, reps, every=()):
    s = (work / 'claude-presfast' / name).read_bytes().decode('utf-8').replace('\r\n', '\n')
    for a, b in every:
        assert s.count(a) >= 1, (name, a); s = s.replace(a, b)
    for a, b in reps:
        assert s.count(a) == 1, (name, s.count(a), a); s = s.replace(a, b)
    (here / name).write_bytes(s.encode('utf-8'))

patch('GS_FRONTEND.cpp', [
 ('        m_hostPresentationFrame = std::move(frame.pixels);\n', '        m_hostPresentationFrame.swap(frame.pixels); // claude-cmdpool: the old one is used again\n'),
 ('''        m_hasHostPresentationFrame = hasFrame;
    }

    if (hasFrame)
    {
        // claude-present: recorded now''', '''        m_hasHostPresentationFrame = hasFrame;
    }
    ps2x_gsGiveFrame(std::move(frame.pixels));

    if (hasFrame)
    {
        // claude-present: recorded now'''),
 ('''            std::chrono::steady_clock::time_point at{}; // claude-steady: VsyncMark time
        };
''', '''            std::chrono::steady_clock::time_point at{}; // claude-steady: VsyncMark time
        };

        // claude-cmdpool: std::deque asks for one heap block per Command. They come from the GIF thread and are freed on
        // another thread, so each thread keeps a short list and full lists of 64 change hands under a lock.
        class CommandPool
        {
        public:
            static void *take()
            {
                if (!on())
                    return ::operator new(sizeof(Command));
                Local &l = local();
                if (!l.head)
                {
                    Shared &s = shared();
                    std::lock_guard<std::mutex> lock(s.mutex);
                    if (!s.lists.empty())
                    {
                        l.head = s.lists.back();
                        s.lists.pop_back();
                        l.count = kList;
                    }
                }
                if (!l.head)
                    return ::operator new(sizeof(Command));
                Node *n = l.head;
                l.head = n->next;
                --l.count;
                return n;
            }
            static void give(void *p)
            {
                if (!on())
                {
                    ::operator delete(p);
                    return;
                }
                Local &l = local();
                if (l.count == kList) // full: hand this list over and start a new one
                {
                    Node *list = l.head;
                    l.head = nullptr;
                    l.count = 0u;
                    Shared &s = shared();
                    {
                        std::lock_guard<std::mutex> lock(s.mutex);
                        if (s.lists.size() < kMaxLists)
                        {
                            s.lists.push_back(list);
                            list = nullptr;
                        }
                    }
                    freeList(list);
                }
                Node *n = static_cast<Node *>(p);
                n->next = l.head;
                l.head = n;
                ++l.count;
            }

        private:
            struct Node
            {
                Node *next;
            };
            static constexpr uint32_t kList = 64u;
            static constexpr size_t kMaxLists = 1024u; // 65536 blocks
            struct Local
            {
                Node *head = nullptr;
                uint32_t count = 0u;
                ~Local() { freeList(head); }
            };
            struct Shared
            {
                std::mutex mutex;
                std::vector<Node *> lists;
            };
            static void freeList(Node *n)
            {
                while (n)
                {
                    Node *next = n->next;
                    ::operator delete(n);
                    n = next;
                }
            }
            static Local &local()
            {
                thread_local Local l;
                return l;
            }
            static Shared &shared()
            {
                static Shared *s = new Shared; // never freed: threads may end after it
                return *s;
            }
            static bool on()
            {
#ifdef CMDPOOL_AB
                return g_cmdpoolOn.load(std::memory_order_relaxed);
#endif
                static const bool e = []
                {
                    const char *v = std::getenv("PS2X_GS_CMD_POOL");
                    const bool enabled = !(v && v[0] == '0');
                    std::fprintf(stderr, "[gs-pool] drawing commands of %zu bytes: %s\\n", sizeof(Command),
                                 enabled ? "blocks are reused (PS2X_GS_CMD_POOL=0 = off)" : "a new heap block each (PS2X_GS_CMD_POOL=0)");
                    return enabled;
                }();
                return e;
            }
        };
        template <class T>
        struct CommandAlloc
        {
            using value_type = T;
            using is_always_equal = std::true_type;
            CommandAlloc() = default;
            template <class U>
            CommandAlloc(const CommandAlloc<U> &) {}
            T *allocate(size_t n)
            {
                if constexpr (std::is_same_v<T, Command>)
                    if (n == 1u)
                        return static_cast<T *>(CommandPool::take());
                return std::allocator<T>{}.allocate(n);
            }
            void deallocate(T *p, size_t n)
            {
                if constexpr (std::is_same_v<T, Command>)
                    if (n == 1u)
                    {
                        CommandPool::give(p);
                        return;
                    }
                std::allocator<T>{}.deallocate(p, n);
            }
            template <class U>
            bool operator==(const CommandAlloc<U> &) const { return true; }
        };
        using CommandDeque = std::deque<Command, CommandAlloc<Command>>;
'''),
], every=[('std::deque<Command>', 'CommandDeque'), ('    if (m_debugHistoryPaused)\n', '    if (m_debugHistoryPaused || historyOff()) // claude-cmdpool\n')])

patch('GS_CPU_BACKEND.cpp', [
 ('    if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))\n',
  '    takeSpareFrame(result.pixels); // claude-cmdpool\n'
  '    if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))\n'),
])
f = (here / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')
at = f.index('\n', f.rindex('\n#include ') + 1) + 1
f = f[:at] + '''
// claude-cmdpool
#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>
void ps2x_gsGiveFrame(std::vector<uint8_t> &&v); // GS_CPU_BACKEND.cpp
#ifdef CMDPOOL_AB
std::atomic<bool> g_cmdpoolOn{true};
static const bool g_cmdpoolWatch = []
{
    std::thread([]
    {
        for (;;)
        {
            std::error_code ec;
            g_cmdpoolOn.store(!std::filesystem::exists("ab-off.txt", ec), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }).detach();
    return true;
}();
#endif
static bool historyOff()
{
#ifdef CMDPOOL_AB
    return g_cmdpoolOn.load(std::memory_order_relaxed);
#else
    static const bool off = []
    {
        const char *v = std::getenv("PS2X_GS_DEBUG_HISTORY");
        return !(v && v[0] == '1');
    }();
    return off;
#endif
}
''' + f[at:]
(here / 'GS_FRONTEND.cpp').write_bytes(f.encode('utf-8'))
s = (here / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')
at = s.index('PresentationFrame GSCpuBackend::Present(') if 'PresentationFrame GSCpuBackend::Present(' in s else -1
assert at > 0, 'Present() not found'
s = s[:at] + '''// claude-cmdpool: the buffer of a picture no longer shown, for the next one.
namespace
{
    std::mutex g_spareFrameMutex;
    std::vector<uint8_t> g_spareFrame;
    void takeSpareFrame(std::vector<uint8_t> &v)
    {
        std::lock_guard<std::mutex> lock(g_spareFrameMutex);
        v.swap(g_spareFrame);
        v.clear();
    }
}
#ifdef CMDPOOL_AB
extern std::atomic<bool> g_cmdpoolOn; // GS_FRONTEND.cpp
#endif
void ps2x_gsGiveFrame(std::vector<uint8_t> &&v)
{
    static const bool on = []
    {
        const char *e = std::getenv("PS2X_GS_FRAME_REUSE");
        return !(e && e[0] == '0');
    }();
#ifdef CMDPOOL_AB
    if (!g_cmdpoolOn.load(std::memory_order_relaxed))
        return;
#endif
    if (!on || v.capacity() == 0u)
        return;
    std::lock_guard<std::mutex> lock(g_spareFrameMutex);
    g_spareFrame.swap(v);
}

''' + s[at:]
(here / 'GS_CPU_BACKEND.cpp').write_bytes(s.encode('utf-8'))
print('patched')
