// inline_test.cpp (claude-inline): every helper in inline.h against the original from
// ps2_runtime_macros.h on the same random inputs, including accesses that wrap past the end of RAM.
#define CLAUDE_INLINE_TEST
#include "inline.h"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static bool same128(__m128i a, __m128i b) { return std::memcmp(&a, &b, 16) == 0; }

int main()
{
    std::vector<uint8_t> a(PS2_RAM_SIZE), b(PS2_RAM_SIZE);
    std::mt19937_64 rng(12345);
    for (size_t i = 0; i < a.size(); i += 8) { const uint64_t v = rng(); std::memcpy(&a[i], &v, 8); }
    b = a;
    uint64_t bad = 0, n = 0;
    auto addr = [&]() -> uint32_t {
        const uint64_t r = rng();
        switch (r & 3) {
        case 0: return static_cast<uint32_t>(r >> 8);                                   // anywhere, any high bits
        case 1: return static_cast<uint32_t>(PS2_RAM_SIZE - 1 - ((r >> 8) & 31));       // near the end: wraps
        case 2: return static_cast<uint32_t>((r >> 8) & 31) | (static_cast<uint32_t>(r >> 40) << 25); // start, high bits
        default: return static_cast<uint32_t>(PS2_RAM_SIZE - 16 + ((r >> 8) & 15)) + (static_cast<uint32_t>(r >> 40) << 25);
        }
    };
    for (int it = 0; it < 4000000; ++it, ++n)
    {
        const uint32_t ad = addr();
        __m128i v = _mm_set_epi64x(static_cast<int64_t>(rng()), static_cast<int64_t>(rng()));
        const int idx = static_cast<int>(rng() & 7);
        bad += Ps2ExtractEpi32(v, idx) != Ps2ExtractEpi32_fi(v, idx);
        bad += Ps2ExtractEpi64(v, idx) != Ps2ExtractEpi64_fi(v, idx);
        bad += Ps2FastRead32(a.data(), ad) != Ps2FastRead32_fi(a.data(), ad);
        bad += Ps2FastRead64(a.data(), ad) != Ps2FastRead64_fi(a.data(), ad);
        bad += !same128(Ps2FastRead128(a.data(), ad), Ps2FastRead128_fi(a.data(), ad));
        R5900Context c1{}, c2{};
        for (int r = 0; r < 32; ++r) c1.r[r] = c2.r[r] = _mm_set_epi64x(static_cast<int64_t>(rng()), static_cast<int64_t>(rng()));
        const int reg = static_cast<int>(rng() & 31);
        Ps2SetGprLow64(&c1, reg, v);
        Ps2SetGprLow64_fi(&c2, reg, v);
        for (int r = 0; r < 32; ++r) bad += !same128(c1.r[r], c2.r[r]);
        const uint64_t w = rng();
        switch (it % 3) {
        case 0: Ps2FastWrite32(a.data(), ad, static_cast<uint32_t>(w)); Ps2FastWrite32_fi(b.data(), ad, static_cast<uint32_t>(w)); break;
        case 1: Ps2FastWrite64(a.data(), ad, w); Ps2FastWrite64_fi(b.data(), ad, w); break;
        default: Ps2FastWrite128(a.data(), ad, v); Ps2FastWrite128_fi(b.data(), ad, v); break;
        }
        // compare the 48 bytes around the write, and both ends of RAM (wrapping writes land there)
        const uint32_t off = ad & PS2_RAM_MASK;
        for (uint32_t k = 0; k < 48; ++k) { const uint32_t o = (off - 16u + k) & PS2_RAM_MASK; bad += a[o] != b[o]; }
        for (uint32_t k = 0; k < 16; ++k) { bad += a[k] != b[k]; bad += a[PS2_RAM_SIZE - 1 - k] != b[PS2_RAM_SIZE - 1 - k]; }
    }
    bad += a != b;
    std::printf("inline_test: %llu iterations, %llu mismatches\n", static_cast<unsigned long long>(n), static_cast<unsigned long long>(bad));
    return bad ? 1 : 0;
}
