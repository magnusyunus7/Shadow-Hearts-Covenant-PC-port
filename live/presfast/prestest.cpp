// prestest <vram file> <n> [seed]: Present() with random display set-ups over a 4 MB memory image; prints a hash per picture, then the time of the
// game's usual set-up. Run with PS2X_GS_PRESENT_FAST=0 and without, and compare.
#include "ps2_runtime.h"
#include "runtime/gs/gs_cpu_backend.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <vector>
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
void ps2x_gsPresentInPlace(bool on);
static uint64_t fnv(const std::vector<uint8_t> &v) { uint64_t h = 1469598103934665603ull; for (uint8_t b : v) h = (h ^ b) * 1099511628211ull; return h; }
int main(int argc, char **argv)
{
    std::vector<uint8_t> vram(4u << 20);
    std::mt19937_64 r(argc > 3 ? std::atoi(argv[3]) : 1);
    std::ifstream f(argv[1], std::ios::binary);
    if (!f.read(reinterpret_cast<char *>(vram.data()), vram.size()))
        for (auto &b : vram) b = uint8_t(r());
    GSCpuBackend b; b.Initialize(vram.data(), uint32_t(vram.size()));
    const auto disp = [&](uint32_t w, uint32_t h) { const uint32_t magh = r() % 2 ? 3u : 4u; return uint64_t(r() % 2 ? 0x290u : 0x27Cu) | (uint64_t(0x32) << 12) | (uint64_t(magh) << 23) | (uint64_t(w * (magh + 1) - 1) << 32) | (uint64_t(h - 1) << 44); };
    const auto fb = [&] { static const uint32_t psm[] = {0, 1, 1, 0, 2, 10, 1, 0}; const bool o = r() % 3 == 0; return uint64_t(r() % 4 ? (r() % 5) * 0x70u : r() % 512u) | (uint64_t(r() % 4 ? 8u + r() % 3u : 1u + r() % 32u) << 9) | (uint64_t(psm[r() % 8]) << 15) | (uint64_t(o ? r() % 2048u : 0u) << 32) | (uint64_t(o ? r() % 2048u : r() % 2u) << 43); };
    const int n = std::atoi(argv[2]);
    for (int i = 0; i < n; ++i)
    {
        GSPresentationRequest q{};
        q.pmode = (1u + r() % 3u) | (1u << 2) | ((r() % 16u) << 5 >> 0 & 0xE0u) | ((r() % 256u) << 8);
        q.smode2 = r() % 4u; q.vsyncTick = r() % 2u; q.bgcolor = r() & 0xFFFFFFu;
        q.dispfb1 = fb(); q.dispfb2 = fb(); q.display1 = disp(r() % 4 ? 640 : 1 + r() % 700, r() % 4 ? 448 : 1 + r() % 520); q.display2 = disp(r() % 4 ? 512 : 1 + r() % 700, r() % 4 ? 448 : 1 + r() % 520);
        if (r() % 5 == 0) { q.hasPreferredSource = true; q.preferredDestFbp = uint32_t(q.dispfb1 & 511u); q.preferredSource.fbp = uint32_t(r() % 512u) * 32u; q.preferredSource.fbw = 1u + r() % 16u; q.preferredSource.psm = uint8_t(r() % 2u); }
        ps2x_gsPresentInPlace(i % 2 == 0);
        const PresentationFrame p = b.Present(q);
        std::printf("%d %ux%u %u %u %d %016llx\n", i, p.width, p.height, p.displayFbp, p.sourceFbp, int(p.usedPreferred), (unsigned long long)fnv(p.pixels));
    }
    GSPresentationRequest q{};
    q.pmode = 0x8001u | 4u; q.dispfb1 = (10u << 9) | (1u << 15); q.display1 = 0x290u | (0x32ull << 12) | (3ull << 23) | (2559ull << 32) | (447ull << 44);
    ps2x_gsPresentInPlace(true);
    double best = 1e9; uint32_t w = 0, h = 0;
    for (int i = 0; i < 200; ++i) { const auto t = std::chrono::steady_clock::now(); const auto p = b.Present(q); best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count()); w = p.width; h = p.height; }
    std::fprintf(stderr, "time: %ux%u CT24 %.3f ms\n", w, h, best * 1000);
}
