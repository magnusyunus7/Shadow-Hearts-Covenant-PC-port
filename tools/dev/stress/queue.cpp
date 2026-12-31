// queue <commands> <seed> [producers]: the command queue between the GIF thread and the graphics thread alone (queue.inc, cut out of gs_frontend.cpp by cut.py).
// PS2X_GS_QUEUE, PS2X_GS_FRONT_LEAN, PS2X_GS_CMD_POOL, PS2X_GS_REAP as in the game. Exit code 0 = no mistake. Build and run: py tools/dev/stress/stress.py queue
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <malloc.h>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <immintrin.h>
#include "runtime/gs/gs_types.h"

static std::atomic<long long> g_live{0}, g_liveBytes{0};
#ifndef NO_COUNT
void *operator new(size_t n)
{
    void *p = std::malloc(n ? n : 1u);
    if (!p)
        throw std::bad_alloc();
    std::memset(p, 0xCD, n);
    g_live.fetch_add(1);
    g_liveBytes.fetch_add(static_cast<long long>(_msize(p)));
    return p;
}
void operator delete(void *p) noexcept
{
    if (!p)
        return;
    const size_t n = _msize(p);
    g_live.fetch_sub(1);
    g_liveBytes.fetch_sub(static_cast<long long>(n));
    std::memset(p, 0xDD, n); // whoever still reads it sees it
    std::free(p);
}
void operator delete(void *p, size_t) noexcept { operator delete(p); }
#endif

namespace ps2x_prof { void registerCurrentThread(const char *) {} }
static bool envOn(const char *n) { const char *v = std::getenv(n); return !(v && v[0] == '0'); }
static const bool g_frontLean = envOn("PS2X_GS_FRONT_LEAN");

[[noreturn]] static void fail(const char *what, unsigned long long a = 0, unsigned long long b = 0)
{
    std::printf("FOUND: %s (%llu, %llu)\n", what, a, b);
    std::fflush(stdout);
    std::_Exit(2);
}
struct Rng
{
    uint64_t s;
    explicit Rng(uint64_t x) : s(x * 0x9E3779B97F4A7C15ull + 0x1234567ull) { next(); }
    uint64_t next() { uint64_t z = (s += 0x9E3779B97F4A7C15ull); z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }
    uint32_t below(uint32_t n) { return static_cast<uint32_t>(next() % n); }
};
static void nap(Rng &r, uint32_t often)
{
    const uint32_t k = r.below(often);
    if (k == 0u) std::this_thread::sleep_for(std::chrono::microseconds(r.below(400)));
    else if (k < 4u) std::this_thread::yield();
    else if (k < 12u) for (uint32_t i = r.below(2000); i > 0u; --i) _mm_pause();
}
static std::atomic<uint64_t> g_progress{0}, g_uploads{0}, g_uploadBytes{0}, g_built{0}, g_drains{0}, g_naps{0}, g_maxBatch{0}, g_waits{0};

class Queue
{
public:
    struct HolderSleep { HolderSleep() { g_waits.fetch_add(1, std::memory_order_relaxed); } };
#include "queue.inc"
    static_assert(std::is_trivially_copyable_v<GSPrimitiveBatch> && std::is_trivially_copyable_v<GSTransferCommand> && std::is_trivially_copyable_v<GSTex0Reg> && std::is_trivially_copyable_v<GSTexClutReg>);
    static constexpr uint32_t kProducers = 4u, kAddr = 1u << 14;

    // bytes of 0 and 1, so that every bool is a valid one; the tag (producer, number) in the first eight
    template <class T> static void fillPod(T &t, Rng &r)
    {
        unsigned char b[sizeof(T)];
        uint64_t v = 0;
        for (size_t i = 0; i < sizeof(T); ++i) { if ((i & 63u) == 0u) v = r.next(); b[i] = static_cast<unsigned char>((v >> (i & 63u)) & 1u); }
        std::memcpy(&t, b, sizeof(T));
    }
    static uint64_t tagOf(uint32_t who, uint64_t n) { return (static_cast<uint64_t>(who) << 56) | n; }
    static void makeBatch(GSPrimitiveBatch &b, uint64_t tag) { Rng r(tag ^ 0x55AAull); fillPod(b, r); std::memcpy(&b, &tag, sizeof(tag)); }
    // 0 draw copied, 1 draw built in place, 2.. the other kinds
    static uint32_t flavour(uint64_t tag) { Rng r(tag); const uint32_t k = r.below(20); return k < 4u ? 0u : k < 12u ? 1u : 2u + (k - 12u) % 6u; }
    static void makeOther(Command &c, uint64_t tag)
    {
        Rng r(tag ^ 0xBEEFull);
        c.kind = static_cast<Kind>(1u + flavour(tag) - 2u);
        fillPod(c.batch, r); fillPod(c.tex0, r); fillPod(c.texclut, r); fillPod(c.transfer, r);
        for (uint64_t &v : c.regs) v = r.next();
        c.regs[0] = tag;
        c.psm = static_cast<uint32_t>(r.next()); c.base = static_cast<uint32_t>(r.next()); c.bw = static_cast<uint32_t>(r.next());
        c.x = static_cast<uint32_t>(r.next()); c.y = static_cast<uint32_t>(r.next()); c.value = static_cast<uint32_t>(r.next());
        c.at = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(static_cast<long long>(r.next() >> 2)));
        if (c.kind == Kind::UploadImage)
        {
            c.data.resize(1u + (r.below(8) == 0u ? r.below(20000) : r.below(300)));
            uint64_t v = r.next();
            for (size_t i = 0; i < c.data.size(); ++i) c.data[i] = static_cast<uint8_t>((v >> ((i & 7u) * 8u)) + i);
        }
    }
    static void compare(const Command &c, uint64_t tag, const char *when)
    {
        const uint32_t f = flavour(tag);
        const auto same = [&](const auto &a, const auto &b, const char *what) { if (std::memcmp(&a, &b, sizeof(a)) != 0) { std::printf("%s: ", when); fail(what, tag >> 56, tag & 0xFFFFFFFFFFull); } };
        if (f < 2u)
        {
            GSPrimitiveBatch b;
            makeBatch(b, tag);
            same(c.batch, b, "another draw");
            if (c.kind != Kind::Submit || !c.data.empty() || c.value != 0u || c.regs[6] != 0u || c.psm != 0u)
                fail("a draw with other fields set", tag);
            return;
        }
        Command e;
        makeOther(e, tag);
        same(c.batch, e.batch, "batch"); same(c.tex0, e.tex0, "tex0"); same(c.texclut, e.texclut, "texclut"); same(c.transfer, e.transfer, "transfer"); same(c.regs, e.regs, "regs");
        if (c.kind != e.kind || c.psm != e.psm || c.base != e.base || c.bw != e.bw || c.x != e.x || c.y != e.y || c.value != e.value || c.at != e.at) fail("fields of a command", tag);
        if (c.data != e.data) fail("upload data", tag, c.data.size());
    }

    void send(uint32_t who, uint64_t n)
    {
        const uint64_t tag = tagOf(who, n);
        const uint32_t f = flavour(tag);
        if (f == 0u) { GSPrimitiveBatch b; makeBatch(b, tag); pushWith(b); }
        else if (f == 1u)
        {
            auto build = [tag] { GSPrimitiveBatch b; makeBatch(b, tag); return b; };
            auto after = [this, who, n](const GSPrimitiveBatch &b) { m_where[who][n % kAddr].store(&b, std::memory_order_relaxed); };
            pushWith(std::in_place, build, after);
            g_built.fetch_add(1, std::memory_order_relaxed);
        }
        else
        {
            Command c;
            makeOther(c, tag);
            if (c.kind == Kind::UploadImage) { g_uploads.fetch_add(1, std::memory_order_relaxed); g_uploadBytes.fetch_add(c.data.size(), std::memory_order_relaxed); }
            push(std::move(c));
        }
        m_sent[who].store(n + 1u, std::memory_order_relaxed);
    }
    void sync(uint32_t who)
    {
        const uint64_t n = m_sent[who].load();
        drain();
        if (m_seen[who].load() < n) fail("drain came back too early", m_seen[who].load(), n);
        g_drains.fetch_add(1, std::memory_order_relaxed);
    }

    explicit Queue(uint64_t seed) : m_seed(seed), m_worker([this] { loop(); }) {}
    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_workCv.notify_all();
        if (m_worker.joinable()) m_worker.join();
    }
    ~Queue() { stop(); }
    std::array<std::atomic<uint64_t>, kProducers> m_sent{}, m_seen{};

private:
    // taken like workerLoopAsync does: swap the queue out, go through it with a second iterator ahead, keep some batches alive, hand them to the reaper
    void loop()
    {
        Rng r(m_seed ^ 0x77ull);
        const uint32_t lazy = r.below(3) == 0u ? 400u : 20000u; // a slow GS thread: the queue is full most of the time
        BatchReaper reaper;
        CommandDeque batch;
        std::deque<CommandDeque> retired;
        std::vector<std::pair<const Command *, uint64_t>> kept;
        uint64_t retiredCommands = 0;
        const auto finish = [&](uint64_t n) { { std::lock_guard<std::mutex> lock(m_mutex); m_completed += n; } m_doneCv.notify_all(); };
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
                if (m_queue.empty() && m_stop)
                    break;
                batch.swap(m_queue);
            }
            m_spaceCv.notify_all();
            const size_t want = batch.size();
            if (want == 0u || want > maxQueued()) fail("size of a batch", want, maxQueued());
            uint64_t executed = 0;
            auto ahead = batch.begin();
            for (int i = 0; i < 4 && ahead != batch.end(); ++i) ++ahead;
            for (Command &c : batch)
            {
                if (ahead != batch.end())
                {
                    const char *p = reinterpret_cast<const char *>(&*ahead);
                    for (size_t i = 0; i < sizeof(Command); i += 64u) _mm_prefetch(p + i, _MM_HINT_T0);
                    ++ahead;
                }
                uint64_t tag;
                if (c.kind == Kind::Submit) std::memcpy(&tag, &c.batch, sizeof(tag)); else tag = c.regs[0];
                const uint32_t who = static_cast<uint32_t>(tag >> 56);
                const uint64_t n = tag & 0xFFFFFFFFFFFFFFull;
                if (who >= kProducers || n != m_seen[who].load(std::memory_order_relaxed)) fail("order: command and the one expected", tag, who < kProducers ? m_seen[who].load() : 0u);
                compare(c, tag, "taken");
                if (flavour(tag) == 1u && m_where[who][n % kAddr].load(std::memory_order_relaxed) != &c.batch) fail("a draw is not where it was built", tag);
                if ((tag & 7u) == 3u) kept.push_back({&c, tag});
                m_seen[who].store(n + 1u);
                ++executed;
                g_progress.fetch_add(1, std::memory_order_relaxed);
                nap(r, lazy);
            }
            if (executed != want) fail("commands gone through, size", executed, want);
            uint64_t m = g_maxBatch.load(); while (want > m && !g_maxBatch.compare_exchange_weak(m, want)) {}
            nap(r, 60);
            if (r.below(3) != 0u && retired.size() < 8u)
            {
                bool more;
                { std::lock_guard<std::mutex> lock(m_mutex); more = !m_queue.empty() && !m_stop; }
                if (more)
                {
                    retiredCommands += executed;
                    if (r.below(2)) { retired.push_back(std::move(batch)); batch = {}; }
                    else { retired.emplace_back(); retired.back() = std::move(batch); }
                    if (!batch.empty() || batch.begin() != batch.end()) fail("a moved batch is not empty");
                    continue;
                }
            }
            for (const auto &[c, tag] : kept) compare(*c, tag, "kept");
            kept.clear();
            reaper.reap(retired, batch);
            if (!batch.empty() || batch.size() != 0u || !retired.empty()) fail("the reaper left something");
            finish(executed + retiredCommands);
            retiredCommands = 0;
        }
        for (const auto &[c, tag] : kept) compare(*c, tag, "kept, at the end");
        retired.clear();
        if (retiredCommands) finish(retiredCommands);
    }
    const uint64_t m_seed;
    mutable std::mutex m_mutex;
    mutable std::condition_variable m_doneCv;
    std::condition_variable m_workCv, m_spaceCv;
    CommandDeque m_queue;
    uint64_t m_submitted = 0, m_completed = 0;
    bool m_stop = false;
    std::array<std::array<std::atomic<const void *>, kAddr>, kProducers> m_where{};
    std::thread m_worker;

public:
    static size_t freeBlocks() { return CommandDeque::freeBlocks().blocks.size(); }
    static size_t freeCapacity() { return CommandDeque::freeBlocks().blocks.capacity(); }
    static uint32_t room() { return CommandDeque::room(); }
    static size_t commandSize() { return sizeof(Command); }

    // One thread, against std::deque<tag>: everything a CommandDeque can do.
    static uint64_t model(uint64_t seed, uint32_t steps)
    {
        Rng r(seed);
        std::array<CommandDeque, 4> q;
        std::array<std::deque<uint64_t>, 4> e;
        uint64_t n = 0, made = 0;
        const auto check = [&](uint32_t i) {
            if (q[i].size() != e[i].size() || q[i].empty() != e[i].empty()) fail("model: size", q[i].size(), e[i].size());
            size_t k = 0;
            for (Command &c : q[i]) { if (k >= e[i].size()) fail("model: too many"); compare(c, e[i][k++], "model"); }
            if (k != e[i].size()) fail("model: too few", k, e[i].size());
        };
        for (uint32_t s = 0; s < steps; ++s)
        {
            const uint32_t i = r.below(4), j = r.below(4), op = r.below(20);
            if (op < 11u)
                for (uint32_t k = r.below(op < 9u ? 6u : 70u); k > 0u; --k)
                {
                    const uint64_t tag = tagOf(0, n++);
                    if (flavour(tag) < 2u) { GSPrimitiveBatch b; makeBatch(b, tag); q[i].emplace_back(b); }
                    else { Command c; makeOther(c, tag); q[i].emplace_back(std::move(c)); }
                    e[i].push_back(tag); ++made;
                }
            else if (op < 13u) { q[i].clear(); e[i].clear(); }
            else if (op < 15u) { q[i].swap(q[j]); if (i != j) e[i].swap(e[j]); }
            else if (op < 17u) { CommandDeque &from = q[j]; q[i] = std::move(from); if (i != j) { e[i] = std::move(e[j]); e[j].clear(); } }
            else if (op == 17u) { CommandDeque t(std::move(q[i])); check(i == 0 ? 1 : 0); if (!q[i].empty()) fail("model: moved from, not empty"); q[i] = std::move(t); }
            else check(i);
            if (r.below(8) == 0u) check(j);
        }
        for (uint32_t i = 0; i < 4u; ++i) check(i);
        return made;
    }
    // more commands than the free list keeps
    static void many(uint32_t n)
    {
        CommandDeque q;
        for (uint32_t i = 0; i < n; ++i) { Command c; q.emplace_back(std::move(c)); }
        if (q.size() != n) fail("many: size", q.size());
        q.clear();
        if (freeBlocks() * room() > CommandDeque::kMaxFree) fail("free list over its limit", freeBlocks());
    }
    void pushPlain(uint64_t n) { for (uint64_t i = 0; i < n; ++i) { Command c; makeOther(c, 0x5000 + i); c.data.assign(100, 1); push(std::move(c)); } }
};

static void leaks(const char *when, long long base)
{
#ifndef NO_COUNT
    const long long now = g_live.load() - static_cast<long long>(Queue::freeBlocks()) - (Queue::freeCapacity() ? 1 : 0);
    if (now != base) { std::printf("%s: ", when); fail("heap blocks now, before", static_cast<unsigned long long>(now), static_cast<unsigned long long>(base)); }
#endif
}

int main(int argc, char **argv)
{
    const uint64_t total = argc > 1 ? std::strtoull(argv[1], nullptr, 0) : 100000u, seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 1u;
    const uint32_t producers = argc > 3 ? static_cast<uint32_t>(std::atoi(argv[3])) : 1u;
    std::atomic<bool> over{false};
    std::thread watch([&] {
        uint64_t last = ~0ull; int still = 0;
        while (!over.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); const uint64_t p = g_progress.load(); still = p == last ? still + 1 : 0; last = p; if (still > 100) fail("no progress for 10 s: hangs at command", p); }
    });
    { if (!std::getenv("QTEST_THREADS_ONLY")) Queue::model(seed, 200); g_progress.fetch_add(1); { auto q = std::make_unique<Queue>(1); for (uint64_t i = 0; i < 300; ++i) q->send(0, i); } } // everything made once is there
    const long long base = g_live.load() - static_cast<long long>(Queue::freeBlocks()) - (Queue::freeCapacity() ? 1 : 0);
    uint64_t modelled = 0;
    for (uint32_t i = std::getenv("QTEST_THREADS_ONLY") ? 40u : 0u; i < 40u; ++i) { modelled += Queue::model(seed * 1000u + i, 1500); g_progress.fetch_add(1); leaks("model", base); }
    Rng r(seed);
    uint64_t sent = 0, rounds = 0, stoppedFull = 0;
    while (sent < total)
    {
        auto q = std::make_unique<Queue>(r.next());
        const uint64_t mean = std::array<uint64_t, 4>{100u, 1000u, 5000u, 40000u}[r.below(4)];
        std::vector<std::thread> t;
        std::atomic<bool> halt{false};
        for (uint32_t p = 0; p < producers; ++p)
        {
            const uint64_t n = r.below(static_cast<uint32_t>(mean)), s = r.next();
            t.emplace_back([&, p, n, s] {
                Rng x(s);
                const uint32_t lazy = x.below(3) == 0u ? 400u : 20000u;
                for (uint64_t i = 0; i < n && !halt.load(std::memory_order_relaxed); ++i)
                {
                    q->send(p, i);
                    nap(x, lazy);
                    if (x.below(3000) == 0u) q->sync(p);
                    if (x.below(400) == 0u && i + 1u < n) // one command for a thread that is asleep, and wait for it: finds a lost wake-up
                    {
                        q->sync(p);
                        std::this_thread::sleep_for(std::chrono::microseconds(200 + x.below(300)));
                        q->send(p, ++i);
                        q->sync(p);
                    }
                }
            });
        }
        if (r.below(3) == 0u) { std::this_thread::sleep_for(std::chrono::microseconds(r.below(30000))); halt = true; } // stop in the middle
        for (std::thread &x : t) x.join();
        uint64_t s = 0, seen = 0;
        for (uint32_t p = 0; p < producers; ++p) { s += q->m_sent[p].load(); seen += q->m_seen[p].load(); }
        if (seen < s) ++stoppedFull;
        q->stop(); // the queue is often not empty here; everything sent before must still be done
        for (uint32_t p = 0; p < producers; ++p) if (q->m_seen[p].load() != q->m_sent[p].load()) fail("lost at the stop: done, sent", q->m_seen[p].load(), q->m_sent[p].load());
        if (r.below(4) == 0u) q->pushPlain(r.below(16)); // left in the queue when it is destroyed
        q.reset();
        std::vector<std::thread>().swap(t);
        leaks("round", base);
        sent += s; ++rounds;
    }
    Queue::many(80000); leaks("many", base);
    over = true; watch.join();
    std::printf("OK: %llu commands through the threads in %llu rounds (%llu stopped with commands waiting), %llu more in the model; %llu draws built in place, %llu uploads with %.1f MB, %llu drains, %llu waits; longest batch %llu, limit %zu, %u per block, command %zu bytes; %zu free blocks, no leaked heap block\n",
                (unsigned long long)sent, (unsigned long long)rounds, (unsigned long long)stoppedFull, (unsigned long long)modelled, (unsigned long long)g_built.load(), (unsigned long long)g_uploads.load(), g_uploadBytes.load() / 1e6,
                (unsigned long long)g_drains.load(), (unsigned long long)g_waits.load(), (unsigned long long)g_maxBatch.load(), Queue::maxQueued(), Queue::room(), Queue::commandSize(), Queue::freeBlocks());
}
