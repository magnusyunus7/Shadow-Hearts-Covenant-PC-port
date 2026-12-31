// upload <jobs> [seed]: the pool of threads that writes texture uploads (LateUploadPool, cut out of gs_cpu_backend.cpp by cut.py) alone: random jobs back to
// back, random delays in the threads, every byte compared; the job, its source and its target are spoiled and freed right after run().
// Exit code 0 = every job right. Build and run: py tools/dev/stress/stress.py upload
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <chrono>
#include <immintrin.h>
#include <windows.h>
static std::atomic<uint64_t> g_delays[4], g_bad{0};
static bool g_delay = true;
static thread_local uint64_t t_r = 0;
static uint64_t rnd() { if (!t_r) t_r = (uint64_t(GetCurrentThreadId()) << 20) ^ __rdtsc() | 1; t_r ^= t_r << 13; t_r ^= t_r >> 7; t_r ^= t_r << 17; return t_r; }
static void point(int n)
{
    if (!g_delay) return;
    const uint64_t r = rnd() % 4096;
    if (r < 200) { g_delays[n].fetch_add(1, std::memory_order_relaxed); for (uint64_t i = rnd() % 3000; i--;) _mm_pause(); }
    else if (r < 260) { g_delays[n].fetch_add(1, std::memory_order_relaxed); SwitchToThread(); }
    else if (r == 300) { g_delays[n].fetch_add(1, std::memory_order_relaxed); Sleep(1); }
}
#define LATE_TEST_POINT(n) point(n)
#include "latepool.inc"
struct Job { uint64_t magic; const uint8_t *src; uint8_t *dst; uint8_t *count; uint32_t bytes, rows; };
static void row(const void *c, uint32_t r)
{
    const Job &j = *static_cast<const Job *>(c);
    if (j.magic != 0x1234567890abcdefull || r >= j.rows) { g_bad.fetch_add(1); return; }
    std::memcpy(j.dst + size_t(r) * j.bytes, j.src + size_t(r) * j.bytes, j.bytes);
    ++j.count[r];
}
int main(int argc, char **argv)
{
    const uint64_t jobs = argc > 1 ? strtoull(argv[1], 0, 0) : 1000000; t_r = argc > 2 ? strtoull(argv[2], 0, 0) : 12345;
    uint64_t rows = 0, wrong = 0, bytes = 0; const auto t0 = std::chrono::steady_clock::now();
    const size_t kMax = 600 * 160; std::vector<uint8_t> dst(kMax + 64), cnt(700); auto slots = std::make_unique<Job[]>(256); Job *j;
    for (uint64_t n = 0; n < jobs; ++n)
    {
        const uint32_t h = uint32_t(rnd() % 4 ? 1 + rnd() % 64 : 1 + rnd() % 600), b = uint32_t(1 + rnd() % 160), size = h * b;
        auto src = std::make_unique<uint8_t[]>(size); uint64_t x = rnd(); for (uint32_t i = 0; i < size; ++i) { if (!(i & 7)) x = x * 6364136223846793005ull + 1442695040888963407ull; src[i] = uint8_t(x >> (8 * (i & 7))); }
        std::memset(dst.data(), 0xEE, size + 64); std::memset(cnt.data(), 0, h + 8);
        j = &slots[n & 255]; // the address differs from job to job, so an old one is noticed
        *j = {0x1234567890abcdefull, src.get(), dst.data(), cnt.data(), b, h};
        LateUploadPool::get().run(h, row, j);
        j->magic = 0xDEAD; j->src = nullptr; j->rows = 0;
        bool ok = !std::memcmp(dst.data(), src.get(), size); for (int i = 0; i < 64; ++i) ok &= dst[size + i] == 0xEE;
        for (uint32_t r = 0; r < h + 8; ++r) ok &= cnt[r] == (r < h);
        std::memset(src.get(), 0x55, size); wrong += !ok; rows += h; bytes += size;
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%llu jobs, %llu rows, %llu MB, wrong jobs %llu, late looks at a finished job %llu, delays %llu %llu %llu %llu, %.1f s\n", (unsigned long long)jobs, (unsigned long long)rows, (unsigned long long)(bytes >> 20), (unsigned long long)wrong, (unsigned long long)g_bad.load(),
        (unsigned long long)g_delays[0].load(), (unsigned long long)g_delays[1].load(), (unsigned long long)g_delays[2].load(), (unsigned long long)g_delays[3].load(), s);
    std::fflush(stdout); std::_Exit(wrong || g_bad.load() ? 1 : 0);
}
