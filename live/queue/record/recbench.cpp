// recbench (claude-swrec): replays a file of PS2X_GS_RECORD (gsrec.h) through the threaded GS front end.
// REC_RECORDS=<n>: only the first n records, to find where two builds part.
// usage: recbench <cpu|amd> <sprite.spv> <passes> <file.rec> <flat|paced> [out.vram]
//   flat  = everything as fast as it is taken. paced = every packet and VBlank mark at the time it came in the game.
// Prints per pass: time, VBlanks shown late (paced), cycles per kind of thread (GSWorker, GSHelper, ...; "feeder" and "reader" are this program's own),
// a hash of the final video memory, and whether it is the video memory the game had at the end of the recording.
// REC_LOAD=<n>: n more threads busy REC_LOAD_PCT (50) per cent of the time, in place of the game's other threads. REC_AHEAD=<MB read ahead, 64>.
// REC_TEST builds also: recbench make <cpu|amd> <sprite.spv> <in.vram> <in.gif> <seconds> <ms per loop>: feeds an old capture again and again, with VBlank marks, for the recorder
//   (PS2X_GS_RECORD...), and PS2X_GS_RECORD_AT=-1 records a replay from its first packet.
#include "gpu_replay.h"
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include "gsrec.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#include <tlhelp32.h>
#include <immintrin.h>

extern const uint32_t g_ps2RecompiledFunctionTableBase = 0;
extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
void ps2x_mtvuSync(int) {}
void ps2x_mtvuSetGsWriteRegister(void (*)(void *, unsigned char, unsigned long long), void *) {}
bool ps2x_mtvuDeferVsyncMark(const unsigned long long *const) { return false; }
bool ps2x_mtvuOnWorkerThread() { return false; }
bool ps2x_mtvuDeferGsWriteRegister(unsigned char, unsigned long long) { return false; }
bool ps2x_mtvuActive() { return false; }
// The front end's:
void ps2x_gsVsyncMarkValues(const uint64_t regs[7]);
uint64_t ps2x_gsSnapSeq();
void ps2x_gsWaitSnap(uint64_t after, uint32_t ms);
#ifdef REC_TEST
void ps2x_gsRecordNow();
bool ps2x_gsRecordBusy();
#endif

using Clock = std::chrono::steady_clock;
static uint64_t fnv(const uint8_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static double number(const char *name, double def)
{
    const char *v = std::getenv(name);
    return v && *v ? std::atof(v) : def;
}
static void fail(const char *why)
{
    std::fprintf(stderr, "recbench: %s\n", why);
    std::fflush(nullptr);
    std::_Exit(3);
}

// Cycles used so far by the threads of this program, added up by name.
static std::map<std::string, uint64_t> threadCycles()
{
    std::map<std::string, uint64_t> out;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e{sizeof(e)};
    for (BOOL ok = Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e))
    {
        if (e.th32OwnerProcessID != GetCurrentProcessId())
            continue;
        const HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID);
        if (!t)
            continue;
        ULONG64 cycles = 0;
        PWSTR name = nullptr;
        std::string key = "unnamed";
        if (SUCCEEDED(GetThreadDescription(t, &name)) && name)
        {
            if (name[0])
            {
                key.clear();
                for (PWSTR p = name; *p; ++p)
                    key += static_cast<char>(*p < 128 ? *p : '?');
            }
            LocalFree(name);
        }
        if (QueryThreadCycleTime(t, &cycles))
            out[key] += cycles;
        CloseHandle(t);
    }
    CloseHandle(snap);
    return out;
}

// The file, a record at a time, read ahead by a thread of its own: recordings are larger than the free memory.
class Reader
{
public:
    struct Item
    {
        gsrec::Rec rec;
        const uint8_t *data;
    };
    explicit Reader(const std::string &path) : m_file(std::fopen(path.c_str(), "rb")), m_ahead(static_cast<size_t>(std::max(number("REC_AHEAD", 64.0), 16.0)) << 20)
    {
        if (!m_file)
            fail("cannot open the recording");
        std::setvbuf(m_file, nullptr, _IOFBF, 1u << 20);
        if (std::fread(&head, 1, sizeof(head), m_file) != sizeof(head) || std::memcmp(head.magic, "GSREC1", 7) != 0 || head.headBytes != sizeof(head) || head.vramBytes != PS2_GS_VRAM_SIZE)
            fail("not a recording");
        if (head.gsBytes != sizeof(GS) || head.stateBytes > sizeof(GS))
            fail("the recording was made with another gs_frontend.h");
        state.resize(head.stateBytes);
        vram.resize(head.vramBytes);
        if (std::fread(state.data(), 1, state.size(), m_file) != state.size() || std::fread(vram.data(), 1, vram.size(), m_file) != vram.size())
            fail("the recording ends in its first part");
        m_thread = std::thread([this] { run(); });
        std::unique_lock<std::mutex> lock(m_mutex); // begin with a full buffer
        m_cv.wait(lock, [this] { return m_end || m_waiting >= m_ahead; });
    }
    ~Reader()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_all();
        m_thread.join();
        std::fclose(m_file);
    }
    // False at the end of the file. The data stays until the next call.
    bool next(Item &out)
    {
        while (!m_now || m_pos == m_now->used)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_now)
            {
                m_waiting -= m_now->bytes.size();
                m_spare.push_back(std::move(m_now));
                m_cv.notify_all();
            }
            if (m_full.empty() && !m_end)
            {
                const auto t = Clock::now();
                m_cv.wait(lock, [this] { return m_end || !m_full.empty(); });
                diskWait += std::chrono::duration<double>(Clock::now() - t).count();
            }
            if (m_full.empty())
                return false;
            m_now = std::move(m_full.front());
            m_full.pop_front();
            m_pos = 0;
        }
        std::memcpy(&out.rec, m_now->bytes.data() + m_pos, sizeof(out.rec));
        out.data = m_now->bytes.data() + m_pos + 32u;
        m_pos += 32u + ((size_t{out.rec.size} + 15u) & ~size_t{15u});
        return true;
    }
    gsrec::Head head{};
    std::vector<uint8_t> state, vram;
    double diskWait = 0.0;

private:
    static constexpr size_t kBlock = 8u << 20;
    struct Block
    {
        std::vector<uint8_t> bytes;
        size_t used = 0;
    };
    void give(std::unique_ptr<Block> &b)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (b && b->used)
            m_full.push_back(std::move(b));
        b.reset();
        m_cv.notify_all();
    }
    void run()
    {
        SetThreadDescription(GetCurrentThread(), L"reader");
        std::unique_ptr<Block> b;
        gsrec::Rec r;
        while (std::fread(&r, 1, sizeof(r), m_file) == sizeof(r) && r.magic == gsrec::kRec)
        {
            const size_t need = 32u + ((size_t{r.size} + 15u) & ~size_t{15u}); // the data at a multiple of 16, as in the game's memory
            if (b && b->used + need > b->bytes.size())
                give(b);
            if (!b)
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [this] { return m_stop || m_waiting < m_ahead; });
                if (m_stop)
                    return;
                if (!m_spare.empty())
                {
                    b = std::move(m_spare.back());
                    m_spare.pop_back();
                }
                else
                    b = std::make_unique<Block>();
                if (b->bytes.size() < std::max(need, kBlock))
                    b->bytes.resize(std::max(need, kBlock));
                b->used = 0;
                m_waiting += b->bytes.size();
            }
            std::memcpy(b->bytes.data() + b->used, &r, sizeof(r));
            if (std::fread(b->bytes.data() + b->used + 32u, 1, r.size, m_file) != r.size)
                break;
            b->used += need;
            if (r.kind == gsrec::End)
                break;
        }
        give(b);
        std::lock_guard<std::mutex> lock(m_mutex);
        m_end = true;
        m_cv.notify_all();
    }
    std::FILE *m_file;
    const size_t m_ahead;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::unique_ptr<Block>> m_full;
    std::vector<std::unique_ptr<Block>> m_spare;
    std::unique_ptr<Block> m_now;
    size_t m_pos = 0, m_waiting = 0;
    bool m_end = false, m_stop = false;
    std::thread m_thread;
};

static void put64(std::vector<uint8_t> &v, uint64_t x)
{
    for (int i = 0; i < 8; ++i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}
static void setRegisters(GS &gs, const std::vector<std::pair<uint8_t, uint64_t>> &regs)
{
    std::vector<uint8_t> p;
    put64(p, regs.size() | (1ull << 15) | (1ull << 60));
    put64(p, 0xEull);
    for (const auto &[reg, value] : regs)
    {
        put64(p, value);
        put64(p, reg);
    }
    gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
}
static void write16x16(GS &gs, const uint32_t (&pixels)[256]) // 32-bit, at the start of video memory
{
    setRegisters(gs, {{0x50, 1ull << 48}, {0x51, 0ull}, {0x52, 16ull | (16ull << 32)}, {0x53, 0ull}});
    std::vector<uint8_t> p;
    put64(p, 64ull | (1ull << 15) | (2ull << 58));
    put64(p, 0ull);
    p.resize(16u + 1024u);
    std::memcpy(p.data() + 16u, pixels, 1024u);
    gs.processGIFPacket(p.data(), static_cast<uint32_t>(p.size()));
}
// Brings a new GS into the recorded state with what every front end offers, so that builds without the recorder can be measured too.
static void restore(GS &gs, uint8_t *vram, const Reader &in)
{
    std::memcpy(vram, in.vram.data(), in.vram.size());
    uint32_t was[256], palette[256];
    for (uint32_t i = 0; i < 256u; ++i)
        was[i] = gs.ReadVram(0u, 0u, 1u, i & 15u, i >> 4u);
    const uint64_t tex0 = (1ull << 14) | (0x13ull << 20); // 8-bit, palette CT32, CSM1
    setRegisters(gs, {{0x06, tex0 | (uint64_t{in.head.cbp[0]} << 37) | (2ull << 61)}, {0x06, tex0 | (uint64_t{in.head.cbp[1]} << 37) | (3ull << 61)}}); // the two CBP registers
    for (uint32_t e = 0; e < 256u; ++e)
        palette[(e & ~0x18u) | ((e & 8u) << 1) | ((e & 16u) >> 1)] = in.head.clut[e] | (uint32_t{in.head.clut[e + 256u]} << 16);
    write16x16(gs, palette);
    setRegisters(gs, {{0x3F, 0ull}, {0x06, tex0 | (1ull << 61)}}); // TEXFLUSH: palettes are read through the texture page cache
    write16x16(gs, was);
    setRegisters(gs, {{0x3F, 0ull}});
    (void)gs.ReadVram(0u, 0u, 1u, 0u, 0u);
    // The registers last: they lie from m_ctx on.
    const GSContext *const ctx = reinterpret_cast<const GSContext *>(reinterpret_cast<const uint8_t *>(&gs.getContextFrame(0)) - offsetof(GSContext, frame));
    std::memcpy(const_cast<GSContext *>(ctx), in.state.data(), in.state.size());
    if (std::memcmp(vram, in.vram.data(), in.vram.size()) != 0)
        fail("video memory was not restored");
}

static void waitUntil(HANDLE timer, Clock::time_point due)
{
    for (;;)
    {
        const auto left = std::chrono::duration_cast<std::chrono::microseconds>(due - Clock::now()).count();
        if (left <= 20)
            return;
        if (left > 300)
        {
            LARGE_INTEGER t;
            t.QuadPart = -(left - 150) * 10;
            SetWaitableTimer(timer, &t, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, INFINITE);
        }
        else
            _mm_pause();
    }
}
static HANDLE makeTimer()
{
    const HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 2u /* high resolution */, TIMER_ALL_ACCESS);
    return t ? t : CreateWaitableTimerW(nullptr, FALSE, nullptr);
}

static std::atomic<bool> g_loadStop{false};
static std::vector<std::thread> startLoad()
{
    std::vector<std::thread> out;
    const double part = std::clamp(number("REC_LOAD_PCT", 50.0), 1.0, 100.0) / 100.0;
    for (int i = 0; i < static_cast<int>(number("REC_LOAD", 0.0)); ++i)
        out.emplace_back([part]
        {
            SetThreadDescription(GetCurrentThread(), L"load");
            const HANDLE timer = makeTimer();
            std::vector<float> a(1u << 16, 1.0f); // 256 KB
            while (!g_loadStop.load(std::memory_order_relaxed))
            {
                const auto t = Clock::now();
                while (Clock::now() - t < std::chrono::microseconds(static_cast<int>(2000 * part)))
                    for (size_t k = 0; k + 8u <= a.size(); k += 8u)
                        _mm256_storeu_ps(&a[k], _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(&a[k]), _mm256_set1_ps(0.999f)), _mm256_set1_ps(0.001f)));
                waitUntil(timer, t + std::chrono::microseconds(2000));
            }
        });
    return out;
}

static void play(const std::string &path, uint8_t *vram, bool paced, int pass, uint64_t &firstHash)
{
    Reader in(path);
    auto gs = std::make_unique<GS>();
    gs->init(vram, PS2_GS_VRAM_SIZE);
    restore(*gs, vram, in);
#ifdef REC_TEST
    ps2x_gsRecordNow();
#endif
    // The VBlank marks: when they came, and when their picture was taken by the drawing threads.
    struct Mark
    {
        int64_t due, done;
    };
    std::vector<Mark> marks(100000);
    std::atomic<uint64_t> pushed{0};
    std::atomic<bool> stop{false};
    const auto t0 = Clock::now();
    const auto since = [t0] { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count(); };
    std::thread watch([&]
    {
        SetThreadDescription(GetCurrentThread(), L"watch");
        uint64_t seen = 0;
        while (!stop.load() || seen < pushed.load())
        {
            ps2x_gsWaitSnap(seen, 20u);
            const uint64_t now = std::min<uint64_t>(ps2x_gsSnapSeq(), marks.size());
            const int64_t at = since();
            for (; seen < now; ++seen)
                marks[seen].done = at;
            if (stop.load() && seen < pushed.load() && at - marks[pushed.load() - 1u].due > 5000000000ll)
                break;
        }
    });
    const HANDLE timer = makeTimer();
    const auto before = threadCycles();
    Reader::Item it;
    uint64_t records = 0, size = 0, count = 0, late = 0;
    int64_t lastNs = 0, worst = 0;
    std::vector<uint8_t> scratch, theirs;
    std::string end = "the file has no end (program closed while recording?)";
    const uint64_t limit = static_cast<uint64_t>(number("REC_RECORDS", 1e15));
    while (in.next(it))
    {
        if (records >= limit)
        {
            end = "stopped at REC_RECORDS";
            break;
        }
        const gsrec::Rec &r = it.rec;
        const uint8_t *const d = it.data;
        uint64_t q[7];
        uint32_t w[7];
        std::memcpy(q, d, std::min<size_t>(r.size, sizeof(q)));
        std::memcpy(w, d, std::min<size_t>(r.size, sizeof(w)));
        if (r.kind == gsrec::End)
        {
            end = r.more == 0u ? "complete" : r.more == 1u ? "stopped early, disk too slow" : "stopped early, could not be written";
            if (r.more == 0u)
                theirs.assign(d, d + r.size);
            break;
        }
        if (paced)
        {
            waitUntil(timer, t0 + std::chrono::nanoseconds(r.ns));
            worst = std::max(worst, since() - r.ns);
            late += since() - r.ns > 1000000 ? 1u : 0u;
        }
        lastNs = r.ns;
        ++records;
        size += r.size;
        switch (r.kind)
        {
        case gsrec::Gif: gs->processGIFPacket(d, r.size); break;
        case gsrec::GifPacked: (void)gs->processNativePackedGIFPacket(d, r.size); break;
        case gsrec::Vsync:
            if (count < marks.size())
            {
                marks[count] = {paced ? r.ns : since(), -1};
                pushed.store(++count);
            }
            ps2x_gsVsyncMarkValues(q);
            break;
        case gsrec::Reg: gs->writeRegister(r.reg, q[0]); break;
        case gsrec::Image: gs->uploadImageNative(q[0], q[1], q[2], q[3], d + 32, r.size - 32u); break;
        case gsrec::Clear: gs->clearFramebufferContext(r.reg, w[0]); break;
        case gsrec::ClearActive: gs->clearActiveFramebuffer(w[0]); break;
        case gsrec::Write: gs->WriteVram(w[0], w[1], w[2], w[3], w[4], w[5]); break;
        case gsrec::Read: (void)gs->ReadVram(w[0], w[1], w[2], w[3], w[4]); break;
        case gsrec::Consume:
            scratch.resize(w[0]);
            (void)gs->consumeLocalToHostBytes(scratch.data(), w[0]);
            break;
        default: fail("unknown record");
        }
    }
    (void)gs->ReadVram(0u, 0u, 1u, 0u, 0u); // everything drawn
    const double secs = since() / 1e9;
    const auto after = threadCycles();
    stop.store(true);
    watch.join();
    CloseHandle(timer);
    const uint64_t hash = fnv(vram, PS2_GS_VRAM_SIZE);
    std::printf("pass %d %s: %.3f s for %.3f s of the game (%llu records, %.1f MB, %s), waited %.0f ms for the disk\n", pass, paced ? "paced" : "flat", secs, lastNs / 1e9,
                (unsigned long long)records, size / 1e6, end.c_str(), in.diskWait * 1e3);
    if (count)
    {
        std::string when;
        int listed = 0;
        for (uint64_t i = 0; paced && i < count; ++i)
            if (marks[i].done - marks[i].due > 16683333 && ++listed <= 12)
            {
                char text[48];
                std::snprintf(text, sizeof(text), " %.2f (%.0f ms)", marks[i].due / 1e9, (marks[i].done - marks[i].due) / 1e6);
                when += text;
            }
        std::vector<double> lag;
        size_t missing = 0;
        for (uint64_t i = 0; i < count; ++i)
            if (marks[i].done < 0)
                ++missing;
            else
                lag.push_back((marks[i].done - marks[i].due) / 1e6);
        std::sort(lag.begin(), lag.end());
        const auto over = [&](double ms) { return static_cast<size_t>(lag.end() - std::upper_bound(lag.begin(), lag.end(), ms)); };
        const auto at = [&](double p) { return lag.empty() ? 0.0 : lag[static_cast<size_t>(p * (lag.size() - 1u))]; };
        if (paced)
            std::printf("  VBlanks %llu: late by more than one %zu, by more than two %zu; behind (ms) half %.1f, 95%% %.1f, most %.1f%s | packets given over 1 ms late %llu, most %.1f ms\n",
                        (unsigned long long)count, over(1000.0 / 59.94), over(2000.0 / 59.94), at(0.5), at(0.95), at(1.0), missing ? " (SOME NEVER SHOWN)" : "",
                        (unsigned long long)late, worst / 1e6),
                when.empty() ? 0 : std::printf("  late at second:%s%s\n", when.c_str(), listed > 12 ? " ..." : "");
        else
            std::printf("  VBlanks %llu, %.1f per second\n", (unsigned long long)count, count / secs);
    }
    std::printf("  Gcyc:");
    double sum = 0.0;
    std::string mainName = "unnamed";
    for (const auto &[name, cycles] : after)
    {
        const auto b = before.find(name);
        const double c = (cycles - (b == before.end() ? 0u : std::min(b->second, cycles))) / 1e9;
        if (c >= 0.0005)
            std::printf(" %s %.3f", name.c_str(), c);
        if (name != "feeder" && name != "reader" && name != "watch" && name != "load")
            sum += c;
    }
    std::printf(" | drawing %.3f\n", sum);
    size_t pages = 0;
    if (!theirs.empty())
        for (size_t p = 0; p < theirs.size(); p += 8192u)
            pages += std::memcmp(vram + p, theirs.data() + p, 8192u) != 0 ? 1u : 0u;
    std::printf("  vram=%016llx", (unsigned long long)hash);
    if (theirs.empty())
        std::printf(" (no picture of the game to compare with)");
    else if (pages == 0u)
        std::printf(" SAME as in the game");
    else
        std::printf(" OTHER than in the game: %zu of 512 pages", pages);
    if (pass == 0)
        firstHash = hash;
    std::printf("%s\n", hash == firstHash ? "" : ", OTHER than in pass 0");
    std::fflush(stdout);
}

#ifdef REC_TEST
static void make(uint8_t *vram, const char *vramFile, const char *gifFile, double secs, double loopMs)
{
    std::vector<uint8_t> start(PS2_GS_VRAM_SIZE);
    std::ifstream vin(vramFile, std::ios::binary);
    if (!vin.read(reinterpret_cast<char *>(start.data()), start.size()))
        fail("no such capture");
    std::vector<std::vector<uint8_t>> packets;
    std::ifstream gif(gifFile, std::ios::binary);
    uint32_t header[3];
    while (gif.read(reinterpret_cast<char *>(header), sizeof(header)))
    {
        std::vector<uint8_t> p(header[2]);
        if (header[0] != 0x50464947 || !gif.read(reinterpret_cast<char *>(p.data()), p.size()))
            fail("not a capture");
        packets.push_back(std::move(p));
    }
    auto gs = std::make_unique<GS>();
    gs->init(vram, PS2_GS_VRAM_SIZE);
    std::memcpy(vram, start.data(), start.size());
    const uint64_t regs[7] = {0x8002ull, 0ull, 0ull, 0ull, 0x1400ull, (447ull << 44) | (2559ull << 32) | (3ull << 23), 0ull};
    const HANDLE timer = makeTimer();
    const auto t0 = Clock::now();
    uint64_t marks = 0;
    for (uint64_t n = 0; std::chrono::duration<double>(Clock::now() - t0).count() < secs || ps2x_gsRecordBusy(); ++n)
    {
        const size_t k = n % packets.size();
        const auto due = t0 + std::chrono::nanoseconds(static_cast<int64_t>(double(n) / double(packets.size()) * loopMs * 1e6));
        while (t0 + std::chrono::nanoseconds(marks * 16683333ull) <= std::max(due, Clock::now()))
        {
            waitUntil(timer, t0 + std::chrono::nanoseconds(marks * 16683333ull));
            ps2x_gsVsyncMarkValues(regs);
            ++marks;
        }
        waitUntil(timer, due);
        gs->processGIFPacket(packets[k].data(), static_cast<uint32_t>(packets[k].size()));
    }
    std::printf("made: %.2f s, %llu VBlanks\n", std::chrono::duration<double>(Clock::now() - t0).count(), (unsigned long long)marks);
}
#endif

int main(int argc, char **argv)
try
{
    bool making = false;
#ifdef REC_TEST
    making = argc == 8 && std::string(argv[1]) == "make";
#endif
    if (!making && argc < 6)
    {
        std::fprintf(stderr, "usage: recbench <cpu|amd> <sprite.spv> <passes> <file.rec> <flat|paced> [out.vram]\n");
        return 1;
    }
    const auto preset = [](const char *name, const char *value)
    {
        if (!std::getenv(name))
            _putenv_s(name, value);
    };
    preset("PS2X_GS_THREAD", "1"); // the settings of the game's launcher
    preset("PS2X_GS_WORKERS", "8");
    preset("PS2X_GS_QUEUE", "512");
    preset("PS2X_GS_SMALL_RUN_PIXELS", "2048");
    preset("PS2X_GS_VULKAN_BATCH", "0");
    preset("PS2X_GS_BAND_SHIFT", "4");
    SetThreadDescription(GetCurrentThread(), L"feeder");
    timeBeginPeriod(1u);
    std::cout.setstate(std::ios::failbit); // the front end's first log lines, 60 ms of them; the results go through printf
    const bool gpu = std::string(argv[making ? 2 : 1]) == "amd";
    std::vector<uint8_t> systemVram(gpu ? 0u : PS2_GS_VRAM_SIZE);
    uint8_t *vram = systemVram.data();
    if (gpu)
    {
        startGpuReplay(argv[making ? 3 : 2], 0x1002);
        vram = gpuReplayVram();
    }
#ifdef REC_TEST
    if (making)
        make(vram, argv[4], argv[5], std::atof(argv[6]), std::atof(argv[7]));
#endif
    if (!making)
    {
        auto load = startLoad();
        uint64_t hash = 0;
        for (int pass = 0; pass < std::max(1, std::atoi(argv[3])); ++pass)
            play(argv[4], vram, std::string(argv[5]) == "paced", pass, hash);
        g_loadStop.store(true);
        for (std::thread &t : load)
            t.join();
#ifdef REC_TEST
        for (int i = 0; ps2x_gsRecordBusy() && i < 500; ++i) // the last seconds to the disk; a recording still on when the replay ends stays without an end
            Sleep(10);
#endif
        if (argc > 6)
        {
            std::ofstream out(argv[6], std::ios::binary);
            out.write(reinterpret_cast<const char *>(vram), PS2_GS_VRAM_SIZE);
        }
    }
    std::fflush(nullptr);
    if (gpu)
        stopGpuReplay();
    std::_Exit(0);
}
catch (const std::exception &e)
{
    std::fprintf(stderr, "%s\n", e.what());
    return 9;
}
