"""patch_lean.py: less bookkeeping on the GS thread, which is the limit in the heaviest areas (GS_FRONTEND.cpp from claude-cmdpool).
1. A palette loaded again while the queued upload it comes from is still the newest ring work is taken from a small table; if it is
   also the palette in use, nothing is copied at all. (About 13 loads per upload in the heaviest areas.)
2. The next commands are fetched into the cache ahead of time.
3. The state of a draw is compared with the one before once per command, not up to four times.
PS2X_GS_LEAN=0: 1-3 as before. Always on, same results by construction: page masks compared 128 bits at a time, the strips of a draw
without a loop, no heap block per ring barrier.
With -DLEAN_AB (test program) everything but the heap blocks is as before while the file ab-off.txt exists in the current folder."""
from pathlib import Path
here = Path(__file__).resolve().parent; work = here.parent
s = (work / 'claude-cmdpool' / 'GS_FRONTEND.cpp').read_bytes().decode('utf-8').replace('\r\n', '\n')
def rep(a, b, n=1):
    global s
    assert s.count(a) == n, (s.count(a), a); s = s.replace(a, b)
at = s.index('\n', s.rindex('\n#include ') + 1) + 1
s = s[:at] + '''
// claude-lean
#include <smmintrin.h>
#ifdef LEAN_AB
#include <atomic>
#include <filesystem>
#include <thread>
static std::atomic<bool> g_leanOn{true};
static const bool g_leanWatch = []
{
    std::thread([]
    {
        for (;;)
        {
            std::error_code ec;
            g_leanOn.store(!std::filesystem::exists("ab-off.txt", ec), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }).detach();
    return true;
}();
static bool leanOn() { return g_leanOn.load(std::memory_order_relaxed); }
#else
static bool leanOn()
{
    static const bool on = []
    {
        const char *v = std::getenv("PS2X_GS_LEAN");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-lean] palettes loaded again %s\\n",
                     enabled ? "are taken from a table (PS2X_GS_LEAN=0 = off)" : "are read from the upload every time (PS2X_GS_LEAN=0)");
        return enabled;
    }();
    return on;
}
#endif
''' + s[at:]
rep('''        static bool overlaps(const PageMask &a, const PageMask &b)
        {
''', '''        static bool overlaps(const PageMask &a, const PageMask &b)
        {
#ifdef LEAN_AB
            if (leanOn())
#endif
            {
                // claude-lean
                const __m128i *x = reinterpret_cast<const __m128i *>(a.data()), *y = reinterpret_cast<const __m128i *>(b.data());
                const __m128i p = _mm_and_si128(_mm_loadu_si128(x), _mm_loadu_si128(y));
                const __m128i q = _mm_and_si128(_mm_loadu_si128(x + 1), _mm_loadu_si128(y + 1));
                const __m128i r = _mm_and_si128(_mm_loadu_si128(x + 2), _mm_loadu_si128(y + 2));
                const __m128i t = _mm_and_si128(_mm_loadu_si128(x + 3), _mm_loadu_si128(y + 3));
                const __m128i any = _mm_or_si128(_mm_or_si128(p, q), _mm_or_si128(r, t));
                return _mm_testz_si128(any, any) == 0;
            }
''')
rep('using PageMask = std::array<uint64_t, 8>;', 'using PageMask = std::array<uint64_t, 8>;\n        static_assert(sizeof(PageMask) == 64u);')
rep('''            long long minY = static_cast<long long>(std::floor(lo - ofy)) - 1;
            long long maxY = static_cast<long long>(std::ceil(hi - ofy)) + 1;
''', '''            // claude-lean: floor and ceil of values within 1e6 + 4096
            const double dLo = lo - ofy, dHi = hi - ofy;
            long long minY = static_cast<long long>(dLo), maxY = static_cast<long long>(dHi);
            minY -= static_cast<double>(minY) > dLo ? 2 : 1;
            maxY += static_cast<double>(maxY) < dHi ? 2 : 1;
''')
rep('''            uint32_t mask = 0;
            for (long long s = s0; s <= s1; ++s)
                mask |= 1u << static_cast<uint32_t>(s & (kStrips - 1));
            return mask;
''', '''            // claude-lean: s1 - s0 + 1 (1 to 31) bits from bit s0 % 32 on, going round
            static_assert(kStrips == 32u);
            return _rotl((1u << static_cast<uint32_t>(s1 - s0 + 1)) - 1u, static_cast<int>(s0 & 31));
''')
# 3: one comparison per command
rep('''            const bool tme = b.state.prim.tme;
            if (!footCacheEnabled()''', '''            if (m_footFor == &b) // claude-lean: asked before for this command
                return m_foot;
            const bool tme = b.state.prim.tme;
            if (!footCacheEnabled()''')
rep('''                m_foot.ownKnown = false;
            }
            return m_foot;
''', '''                m_foot.ownKnown = false;
            }
            m_footFor = m_footOnce ? &b : nullptr;
            return m_foot;
''')
rep('        FootCache m_foot;\n', '''        FootCache m_foot;
        const GSPrimitiveBatch *m_footFor = nullptr; // claude-lean: the draw m_foot was last compared with, within one command
        bool m_footOnce = false;
''')
# 2: prefetch
rep('''                uint64_t executed = 0;
                for (Command &c : batch)
                {
                    try
                    {
                        if (c.kind == Kind::Submit)
                        {
                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f''', '''                uint64_t executed = 0;
                // claude-lean
                const bool lean = leanOn();
                m_footOnce = lean;
                if (!lean)
                    m_clutLive = nullptr;
                auto ahead = batch.begin();
                if (lean)
                    for (int i = 0; i < 4 && ahead != batch.end(); ++i)
                        ++ahead;
                else
                    ahead = batch.end();
                for (Command &c : batch)
                {
                    m_footFor = nullptr;
                    if (ahead != batch.end())
                    {
                        const char *p = reinterpret_cast<const char *>(&*ahead);
                        for (size_t i = 0; i < sizeof(Command); i += 64u)
                            _mm_prefetch(p + i, _MM_HINT_T0);
                        ++ahead;
                    }
                    try
                    {
                        if (c.kind == Kind::Submit)
                        {
                            if (c.batch.vertexCount == 0u)
                            {
                                ++executed;
                                continue;
                            }
                            if (auto sprite = prepareGpuSprite(c.batch))
                            {
                                const Footprint &f''')
# epochs without heap blocks
rep('        std::deque<Epoch> m_epochs;  ', '''        // claude-lean: a queue that keeps its memory (std::deque took a heap block per epoch)
        class EpochQueue
        {
        public:
            bool empty() const { return m_count == 0u; }
            size_t size() const { return m_count; }
            Epoch &operator[](size_t i) { return m_items[(m_first + i) & (m_items.size() - 1u)]; }
            Epoch &front() { return m_items[m_first]; }
            void pop_front()
            {
                m_first = (m_first + 1u) & (m_items.size() - 1u);
                --m_count;
            }
            void clear() { m_first = m_count = 0u; }
            void push_back(const Epoch &e)
            {
                if (m_count == m_items.size())
                {
                    std::vector<Epoch> more(m_items.size() * 2u);
                    for (size_t i = 0; i < m_count; ++i)
                        more[i] = (*this)[i];
                    m_items.swap(more);
                    m_first = 0u;
                }
                m_items[(m_first + m_count++) & (m_items.size() - 1u)] = e;
            }
        private:
            std::vector<Epoch> m_items{128};
            size_t m_first = 0u, m_count = 0u;
        };
        // claude-lean: palettes taken from queued uploads. One is still right while no ring work was posted since (ops), the upload's
        // epoch is still listed (so every write to its pages since would have been posted as ring work) and no queued draw writes there.
        struct ClutMemo
        {
            uint64_t key = ~0ull, ops = 0, end = 0;
            std::array<uint16_t, 512> read;
            std::vector<uint16_t> fromUp;
        };
        std::array<ClutMemo, 16> m_clutMemo;
        const ClutMemo *m_clutLive = nullptr; // the palette in use is exactly this one, loaded last
        uint64_t m_clutLiveKey = 0, m_clutLiveOps = 0;
        uint64_t m_ringOpsPosted = 1, m_fwdEnd = 0, m_clutMemoHits = 0, m_clutSame = 0;
        static uint64_t clutKey(const GSTex0Reg &t)
        {
            return static_cast<uint64_t>(t.cbp) | (static_cast<uint64_t>(t.cpsm) << 16) | (static_cast<uint64_t>(t.csm) << 24) |
                   (static_cast<uint64_t>(t.csa) << 32) | (static_cast<uint64_t>(t.psm) << 40) | (static_cast<uint64_t>(t.cld) << 48);
        }
        ClutMemo &clutSlot(uint64_t key)
        {
            return m_clutMemo[((key * 0x9E3779B97F4A7C15ull) >> 60) & 15u];
        }
        EpochQueue m_epochs;  ''')
rep('            Epoch e{index + 1u, m_q, m_q};\n', '            ++m_ringOpsPosted; // claude-lean\n            Epoch e{index + 1u, m_q, m_q};\n')
rep('                    ++fromUploads;\n', '                    if (fromUploads == 0u)\n                        m_fwdEnd = e.end; // claude-lean\n                    ++fromUploads;\n')
rep('            m_feCbp[0] = m_feCbp[1] = 0u; // claude-clutring\n', '''            m_feCbp[0] = m_feCbp[1] = 0u; // claude-clutring
            m_clutLive = nullptr; // claude-lean
            for (ClutMemo &m : m_clutMemo)
                m.key = ~0ull;
''')
# 1: the load
rep('''                                bool partial = false;
                                if (clutSkipOn()''', '''                                bool partial = false;
                                // claude-lean
                                const uint64_t key = clutKey(c.tex0);
                                ClutMemo &memo = clutSlot(key);
                                if (lean && memo.key == key && memo.ops == m_ringOpsPosted && !clutCheckOn() && !clutReadsNothing(c.tex0) && !m_epochs.empty() &&
                                    m_epochs.front().end <= memo.end && !footConflicts(f, m_q))
                                {
                                    ++m_stats.clutFwd;
                                    ++m_clutMemoHits;
                                    const uint32_t cbp0 = m_feCbp[0], cbp1 = m_feCbp[1];
                                    clutMirror(c.tex0);
                                    m_ownCacheStale = true;
                                    if (m_clutLive == &memo && m_clutLiveKey == key && m_clutLiveOps == memo.ops && cbp0 == m_feCbp[0] && cbp1 == m_feCbp[1])
                                    {
                                        ++m_clutSame; // in use already, and in the open run
                                        break;
                                    }
                                    std::array<uint16_t, 512> cur;
                                    m_cpu->CopyClutUnlocked(cur);
                                    for (uint16_t i : memo.fromUp)
                                        cur[i] = memo.read[i];
                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                    m_clutLive = &memo;
                                    m_clutLiveKey = key;
                                    m_clutLiveOps = memo.ops;
                                    if (!m_run.empty())
                                        m_runCluts.push_back(cur);
                                    break;
                                }
                                m_clutLive = nullptr;
                                if (clutSkipOn()''')
rep('''                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                }
                                else
                                    runCommand(c, &f);
''', '''                                    m_cpu->SetClutUnlocked(cur, m_feCbp[0], m_feCbp[1]);
                                    if (lean && !partial) // claude-lean
                                    {
                                        memo.key = key;
                                        memo.ops = m_ringOpsPosted;
                                        memo.end = m_fwdEnd;
                                        memo.read = read;
                                        memo.fromUp = fromUp;
                                        m_clutLive = &memo;
                                        m_clutLiveKey = key;
                                        m_clutLiveOps = memo.ops;
                                    }
                                }
                                else
                                    runCommand(c, &f);
''')
rep('" clutfwd=" << m_stats.clutFwd <<', '" clutfwd=" << m_stats.clutFwd << " memo=" << m_clutMemoHits << " same=" << m_clutSame <<')
rep('            startAsyncHelpers();\n            BatchReaper reaper;\n', '''#ifdef LEAN_AB
            SetThreadDescription(GetCurrentThread(), L"GSWorker"); // so that a tool can count its cycles
#endif
            startAsyncHelpers();
            BatchReaper reaper;
''')
rep('static std::atomic<bool> g_leanOn{true};\n', 'static std::atomic<bool> g_leanOn{true};\nextern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();\nextern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void *, const wchar_t *);\n')
(here / 'GS_FRONTEND.cpp').write_bytes(s.encode('utf-8')); print('patched')
