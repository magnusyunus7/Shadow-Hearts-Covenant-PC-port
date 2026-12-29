// prestest <rounds> [fixed]: VBlank pictures with random display registers (or the game's 512x448 ones) through the threaded GS front end; PS2X_GS_PRESENT_SIMD=2 compares both conversions
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>
extern const uint32_t g_ps2RecompiledFunctionTableBase = 0; extern const uint32_t g_ps2RecompiledFunctionTableEnd = 0; extern const uint32_t g_ps2RecompiledFunctionTableSlotCount = 0;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[1]{};
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
void ps2x_mtvuSync(int) {}
void ps2x_mtvuSetGsWriteRegister(void (*)(void *, unsigned char, unsigned long long), void *) {}
bool ps2x_mtvuDeferVsyncMark(const unsigned long long *const) { return false; }
bool ps2x_mtvuOnWorkerThread() { return false; }
bool ps2x_mtvuDeferGsWriteRegister(unsigned char, unsigned long long) { return false; }
bool ps2x_mtvuActive() { return false; }
void ps2x_gsVsyncMarkValues(const uint64_t regs[7]); uint64_t ps2x_gsSnapSeq(); uint32_t ps2x_gsHeldFlips();
uint64_t ps2x_gsLatchedPicture(uint32_t &, uint32_t &, uint32_t &, uint32_t &, bool &);
int main(int argc, char **argv)
{
    const int rounds = std::atoi(argv[1]); const bool fixed = argc > 2; std::mt19937 rng(5);
    std::vector<uint8_t> vram(PS2_GS_VRAM_SIZE); for (size_t i = 0; i < vram.size(); i += 4) { uint32_t v = rng(); std::memcpy(vram.data() + i, &v, 4); }
    static GSRegisters priv{}; GS gs; gs.init(vram.data(), PS2_GS_VRAM_SIZE, &priv);
    std::vector<uint8_t> out; unsigned long long cyc = 0, c0, c1; uint64_t h = 1469598103934665603ull; uint32_t bad = 0, wrongSeq = 0; std::vector<uint8_t> before; uint64_t seqBefore = 0;
    for (int n = 0; n < rounds; ++n)
    {
        uint64_t r[7]{};
        const auto dispfb = [&](uint32_t fbp, uint32_t fbw, uint32_t psm, uint32_t x, uint32_t y) { return uint64_t(fbp) | uint64_t(fbw) << 9 | uint64_t(psm) << 15 | uint64_t(x) << 32 | uint64_t(y) << 43; };
        const auto disp = [&](uint32_t w, uint32_t h, uint32_t m) { return uint64_t(w * (m + 1) - 1) << 32 | uint64_t(h - 1) << 44 | uint64_t(m) << 23; };
        if (fixed) { r[0] = 0x8066; r[1] = 1; r[2] = 0; r[4] = dispfb((n / 2) % 2 ? 112 : 0, 8, 0, 0, 0); r[5] = disp(512, 448, 4); }
        else
        {
            static const uint32_t W[] = {512, 640, 256, 384, 500, 635, 70, 40}, H[] = {448, 224, 512, 300, 65, 600, 30}, F[] = {8, 10, 9, 0, 16, 5};
            r[0] = (rng() % 8 == 0 ? 3 : rng() % 2 + 1) | uint64_t(rng() % 256) << 8 | uint64_t(rng() % 8) << 5; r[1] = rng() % 4; r[6] = rng();
            for (int c = 0; c < 2; ++c) { r[2 + c * 2] = dispfb(rng() % 400, F[rng() % 6], rng() % 6 == 0 ? 2 : rng() % 2, rng() % 3 ? 0 : (rng() % 3 ? rng() % 200 & ~7u : rng() % 200), rng() % 3 ? 0 : rng() % 90); r[3 + c * 2] = disp(W[rng() % 8], H[rng() % 7], rng() % 5); }
            if (rng() % 8 == 0) r[2] = r[4] = 0, r[3] = r[5] = 0;
        }
        if (n % 3 == 0) vram[rng() % vram.size()] ^= 1;
        const uint64_t was = ps2x_gsSnapSeq(); ps2x_gsVsyncMarkValues(r); while (ps2x_gsSnapSeq() == was) std::this_thread::yield();
        do
        {
            QueryThreadCycleTime(GetCurrentThread(), &c0); gs.latchHostPresentationFrame(); QueryThreadCycleTime(GetCurrentThread(), &c1); cyc += c1 - c0;
            uint32_t w = 0, hh = 0, a = 0, b = 0; bool p = false; const bool ok = gs.copyLatchedHostPresentationFrame(out, w, hh, &a, &b, &p);
            uint32_t w2, h2, a2, b2; bool p2; const uint64_t seq = ps2x_gsLatchedPicture(w2, h2, a2, b2, p2);
            if (ok && (w2 != w || h2 != hh || a2 != a || b2 != b || p2 != p)) ++bad;
            if (n && ok && seq == seqBefore && out != before) ++wrongSeq;
            if (n && ok && seq != seqBefore && out == before && !before.empty()) ++wrongSeq;
            before = out; seqBefore = seq;
            for (size_t i = 0; i + 8 <= out.size(); i += 8) { uint64_t v; std::memcpy(&v, out.data() + i, 8); h = (h ^ v) * 1099511628211ull; }
            h = (h ^ w ^ uint64_t(hh) << 16 ^ uint64_t(a) << 32 ^ uint64_t(ok) << 60) * 1099511628211ull;
        } while (ps2x_gsHeldFlips());
    }
    std::printf("rounds %d pictures hash %016llx, %.0fk cycles per latch, info wrong %u, change number wrong %u\n", rounds, (unsigned long long)h, double(cyc) / rounds / 1e3, bad, wrongSeq);
    std::fflush(nullptr); std::_Exit(0);
}
