#include "gpu_replay.h"
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_psmct16.h"
#include "runtime/gs/ps2_gs_psmct32.h"
#include "runtime/gs/ps2_gs_psmt4.h"
#include "runtime/gs/ps2_gs_psmt8.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "ps2_log.h"
#include <atomic>
#include <emmintrin.h>
#include <immintrin.h>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <thread>
#include <mutex>
#include <functional>
#include <condition_variable>

using namespace GSInternal;

namespace
{
    // Parallel rasterisation (DrawRowsUnlocked): this thread's row bands and
    // texture page cache. rowCount 1 = draw every row (the normal path).
    thread_local uint32_t t_rowIndex = 0u;
    thread_local uint32_t t_rowCount = 1u;
    thread_local GSMem::TexturePageCache *t_textureCache = nullptr;
    thread_local const uint16_t *t_clut = nullptr;
    // Palette and TEXA are constant within a primitive. Decode each index on
    // first use, and clear the mask when a worker starts the next primitive.
    thread_local std::array<uint32_t, 256> t_paletteColors;
    thread_local std::array<uint64_t, 4> t_paletteValid;

    // claude-gsraster: band height (1 << shift rows) for the parallel row split;
    // PS2X_GS_BAND_SHIFT; default 2 (4-row bands: better balance across the
    // threads than the old 16 rows, still whole 64-byte lines per thread), or 4
    // (16 rows, as before) with PS2X_GS_FASTRAST=0. Each pixel still has
    // exactly one owner thread, so the output does not depend on it.
    int bandShiftSetting()
    {
        const char *f = std::getenv("PS2X_GS_FASTRAST");
        const int def = (f && f[0] == '0') ? 4 : 2;
        const char *v = std::getenv("PS2X_GS_BAND_SHIFT");
        const int s = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : def;
        return s < 0 ? 0 : s > 8 ? 8 : s;
    }
    const int t_bandShift = bandShiftSetting();

    inline bool rowIsMine(int y)
    {
        return t_rowCount <= 1u || (static_cast<uint32_t>(y >> t_bandShift) % t_rowCount) == t_rowIndex;
    }

    float fabsQ(float q)
    {
        return (std::fabs(q) > 1.0e-8f) ? q : 1.0f;
    }

    u16 Rgba8888ToRgba5551(u32 c)
    {
        uint32_t r = ((c >> 0) & 0xFF) >> 3;
        uint32_t g = ((c >> 8) & 0xFF) >> 3;
        uint32_t b = ((c >> 16) & 0xFF) >> 3;
        uint32_t a = ((c >> 24) & 0xFF) >> 7;

        return (r | (g << 5) | (b << 10) | (a << 15));
    }

    u32 Rgba5551ToRgba8888(u16 c)
    {
        u32 r = ((c >> 0) & 0x1F) << 3;
        u32 g = ((c >> 5) & 0x1F) << 3;
        u32 b = ((c >> 10) & 0x1F) << 3;
        u32 a = ((c >> 15) & 0x01) << 7;

        return (r | (g << 8) | (b << 16) | (a << 24));
    }

    u32 pack32(u8 r, u8 g, u8 b, u8 a)
    {
        return static_cast<u32>(r) | (g << 8) | (b << 16) | (a << 24);
    }

    uint32_t applyTexa(const GSTexaReg &texa, uint8_t psm, uint32_t texel)
    {
        if (psm == GS_PSM_CT32)
            return texel;

        const uint8_t r = static_cast<uint8_t>(texel & 0xFFu);
        const uint8_t g = static_cast<uint8_t>((texel >> 8) & 0xFFu);
        const uint8_t b = static_cast<uint8_t>((texel >> 16) & 0xFFu);
        const bool rgbZero = r == 0u && g == 0u && b == 0u;
        uint8_t a = static_cast<uint8_t>((texel >> 24) & 0xFFu);

        switch (psm)
        {
        case GS_PSM_CT24:
            a = (texa.aem && rgbZero) ? 0u : texa.ta0;
            break;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
            if ((a & 0x80u) != 0u)
                a = texa.ta1;
            else
                a = (texa.aem && rgbZero) ? 0u : texa.ta0;
            break;
        default:
            break;
        }

        return (texel & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
    }

    uint32_t addrPSMCT16Family(uint32_t basePtr, uint32_t width, uint8_t psm, uint32_t x, uint32_t y)
    {
        switch (psm)
        {
        case GS_PSM_CT16:
            return GSPSMCT16::addrPSMCT16(basePtr, width, x, y);
        case GS_PSM_CT16S:
            return GSPSMCT16::addrPSMCT16S(basePtr, width, x, y);
        case GS_PSM_Z16:
            return GSPSMCT16::addrPSMZ16(basePtr, width, x, y);
        case GS_PSM_Z16S:
            return GSPSMCT16::addrPSMZ16S(basePtr, width, x, y);
        default:
            return 0u;
        }
    }

    std::atomic<uint32_t> s_debugPrimitiveCount{0};
    std::atomic<uint32_t> s_debugPixelCount{0};
    std::atomic<uint32_t> s_debugContext1PrimitiveCount{0};
    std::atomic<uint32_t> s_debugFbp150PixelCount{0};

    int wrapTextureCoordinate(int coordinate,
                              int textureSize,
                              uint8_t mode,
                              uint16_t regionMin,
                              uint16_t regionMax)
    {
        switch (mode & 0x3u)
        {
        case 0: // REPEAT
            return static_cast<int>(static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(textureSize - 1));
        case 1: // CLAMP
            return clampInt(coordinate, 0, textureSize - 1);
        case 2: // REGION_CLAMP
            return std::min(std::max(coordinate, static_cast<int>(regionMin)), static_cast<int>(regionMax));
        case 3: // REGION_REPEAT
            return static_cast<int>((static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(regionMin)) | static_cast<uint32_t>(regionMax));
        default:
            return coordinate;
        }
    }

    bool passesAlphaTest(uint64_t testReg, uint8_t alpha)
    {
        if ((testReg & 0x1u) == 0u)
            return true;

        const uint8_t atst = static_cast<uint8_t>((testReg >> 1) & 0x7u);
        const uint8_t aref = static_cast<uint8_t>((testReg >> 4) & 0xFFu);

        switch (atst)
        {
        case 0:
            return false;
        case 1:
            return true;
        case 2:
            return alpha < aref;
        case 3:
            return alpha <= aref;
        case 4:
            return alpha == aref;
        case 5:
            return alpha >= aref;
        case 6:
            return alpha > aref;
        case 7:
            return alpha != aref;
        default:
            return true;
        }
    }

    struct PixelWriteMask
    {
        bool writeRgb = true;
        bool writeAlpha = true;
        bool writeDepth = true;

        bool writesFramebuffer() const
        {
            return writeRgb || writeAlpha;
        }

        bool writesAnything() const
        {
            return writesFramebuffer() || writeDepth;
        }
    };

    PixelWriteMask classifyAlphaTest(uint64_t testReg, uint8_t alpha, uint8_t framePsm)
    {
        const bool pass = passesAlphaTest(testReg, alpha);
        if (pass)
            return {};

        // TEST.AFAIL controls what happens when the alpha comparison fails.
        switch (static_cast<uint8_t>((testReg >> 12) & 0x3u))
        {
        case 1: // FB_ONLY
            return {true, true, false};
        case 2: // ZB_ONLY
            return {false, false, true};
        case 3: // RGB_ONLY
            // RGB_ONLY is only distinct for RGBA32. The GS treats it as
            // FB_ONLY for RGB24 and RGBA16 framebuffers.
            if (framePsm == GS_PSM_CT32)
                return {true, false, false};
            return {true, true, false};
        case 0: // KEEP
        default:
            return {false, false, false};
        }
    }

    bool passesDestinationAlphaTest(uint64_t testReg, uint8_t framePsm, uint32_t rawFramebufferPixel)
    {
        const bool date = ((testReg >> 14) & 0x1u) != 0u;
        if (!date)
            return true;

        const bool datm = ((testReg >> 15) & 0x1u) != 0u;
        switch (framePsm)
        {
        case GS_PSM_CT32:
            return (((rawFramebufferPixel >> 31) & 0x1u) != 0u) == datm;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
            return (((rawFramebufferPixel >> 15) & 0x1u) != 0u) == datm;
        case GS_PSM_CT24:
            // RGB24 has no destination alpha, so DATE always passes.
            return true;
        default:
            return true;
        }
    }

    struct TextureCombineResult
    {
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t a;
    };

    TextureCombineResult combineTexture(const GSTex0Reg &tex,
                                        uint8_t vr,
                                        uint8_t vg,
                                        uint8_t vb,
                                        uint8_t va,
                                        uint8_t tr,
                                        uint8_t tg,
                                        uint8_t tb,
                                        uint8_t ta)
    {
        const bool textureHasAlpha = tex.tcc != 0u;
        TextureCombineResult out{tr, tg, tb, textureHasAlpha ? ta : va};

        switch (tex.tfx)
        {
        case 0: // MODULATE
            out.r = clampU8((tr * vr) >> 7);
            out.g = clampU8((tg * vg) >> 7);
            out.b = clampU8((tb * vb) >> 7);
            out.a = textureHasAlpha ? clampU8((ta * va) >> 7) : va;
            break;
        case 1: // DECAL
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        case 2: // HIGHLIGHT
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? clampU8(ta + va) : va;
            break;
        case 3: // HIGHLIGHT2
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? ta : va;
            break;
        default:
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        }

        return out;
    }

    uint32_t swizzleClutIndexCSM1(uint32_t index)
    {
        // CSM1 swaps address bits 3 and 4. Preserve the remaining bits:
        // 16-bit CLUTs expose a ninth address bit through CSA[4].
        return (index & ~0x18u) | ((index & 0x08u) << 1u) | ((index & 0x10u) >> 1u);
    }

    bool isFourBitIndexedPsm(uint8_t psm)
    {
        return psm == GS_PSM_T4 || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH;
    }

    bool isEightBitIndexedPsm(uint8_t psm)
    {
        return psm == GS_PSM_T8 || psm == GS_PSM_T8H;
    }

    [[maybe_unused]] uint8_t lerpChannel(uint8_t c00, uint8_t c10, uint8_t c01, uint8_t c11, float fx, float fy)
    {
        const float top = static_cast<float>(c00) + (static_cast<float>(c10) - static_cast<float>(c00)) * fx;
        const float bottom = static_cast<float>(c01) + (static_cast<float>(c11) - static_cast<float>(c01)) * fx;
        // floor(x + 0.5) in double equals std::lround(x) for the non-negative values here, without the libm call.
        return clampU8(static_cast<int>(std::floor(static_cast<double>(top + (bottom - top) * fy) + 0.5)));
    }

    // Speed: the four lerpChannel() calls done at once with SSE2. Per lane this
    // is exactly the scalar arithmetic: float top/bottom/result with separate
    // multiplies and adds, then round-half-up via double and clamp to 0..255.
    uint32_t bilinearRgba(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, float fx, float fy)
    {
        const __m128i zero = _mm_setzero_si128();
        auto toFloats = [&](uint32_t c) -> __m128
        {
            __m128i v = _mm_cvtsi32_si128(static_cast<int>(c));
            v = _mm_unpacklo_epi8(v, zero);
            v = _mm_unpacklo_epi16(v, zero);
            return _mm_cvtepi32_ps(v);
        };
        const __m128 f00 = toFloats(c00);
        const __m128 f10 = toFloats(c10);
        const __m128 f01 = toFloats(c01);
        const __m128 f11 = toFloats(c11);
        const __m128 vfx = _mm_set1_ps(fx);
        const __m128 vfy = _mm_set1_ps(fy);
        const __m128 top = _mm_add_ps(f00, _mm_mul_ps(_mm_sub_ps(f10, f00), vfx));
        const __m128 bottom = _mm_add_ps(f01, _mm_mul_ps(_mm_sub_ps(f11, f01), vfx));
        const __m128 res = _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bottom, top), vfy));
        const __m128d half = _mm_set1_pd(0.5);
        // floor(x + 0.5) == truncation for x > -0.5; the lerp of 0..255 values
        // never goes below that, so this matches std::lround as before.
        const __m128d lo = _mm_add_pd(_mm_cvtps_pd(res), half);
        const __m128d hi = _mm_add_pd(_mm_cvtps_pd(_mm_movehl_ps(res, res)), half);
        const __m128i ilo = _mm_cvttpd_epi32(lo); // lanes 0,1 in the low 64 bits
        const __m128i ihi = _mm_cvttpd_epi32(hi);
        const __m128i i32 = _mm_unpacklo_epi64(ilo, ihi);
        const __m128i i16 = _mm_packs_epi32(i32, i32);
        const __m128i u8 = _mm_packus_epi16(i16, i16); // clamps to 0..255 like clampU8
        return static_cast<uint32_t>(_mm_cvtsi128_si32(u8));
    }
}


// claude-gsraster: direct swizzle addressing for the fast triangle path.
// Same page tables as ps2_gs_memory.cpp (32-bit colour and Z layouts), built
// here so the rasteriser can compute an address once per pixel and reuse it
// for the read and the write, instead of going through a function pointer and
// a format switch for every access. PS2X_GS_FASTRAST=0 turns the fast paths off.
namespace fastras
{
    [[msvc::forceinline]] inline uint8_t clampU8(int v)
    {
        return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
    using C32Traits = GSMem::PixelStorageTraits<GSMem::C32>;
    using PageTable32 = C32Traits::PageLookupTableT;

    constexpr C32Traits::BlockLookupTableT kBlockC32{{
        {0, 1, 4, 5, 16, 17, 20, 21},
        {2, 3, 6, 7, 18, 19, 22, 23},
        {8, 9, 12, 13, 24, 25, 28, 29},
        {10, 11, 14, 15, 26, 27, 30, 31}}};
    constexpr C32Traits::BlockLookupTableT kBlockZ32{{
        {24, 25, 28, 29, 8, 9, 12, 13},
        {26, 27, 30, 31, 10, 11, 14, 15},
        {16, 17, 20, 21, 0, 1, 4, 5},
        {18, 19, 22, 23, 2, 3, 6, 7}}};
    constexpr C32Traits::ColumnLookupTableT kColumn32{{
        {0, 1, 4, 5, 8, 9, 12, 13},
        {2, 3, 6, 7, 10, 11, 14, 15},
        {16, 17, 20, 21, 24, 25, 28, 29},
        {18, 19, 22, 23, 26, 27, 30, 31},
        {32, 33, 36, 37, 40, 41, 44, 45},
        {34, 35, 38, 39, 42, 43, 46, 47},
        {48, 49, 52, 53, 56, 57, 60, 61},
        {50, 51, 54, 55, 58, 59, 62, 63}}};

    PageTable32 g_pageC32{};
    PageTable32 g_pageZ32{};

    void initTables()
    {
        C32Traits::InitPageLookupTable(g_pageC32, kBlockC32, kColumn32);
        GSMem::PixelStorageTraits<GSMem::Z32>::InitPageLookupTable(g_pageZ32, kBlockZ32, kColumn32);
    }

    bool readEnabled()
    {
        const char *v = std::getenv("PS2X_GS_FASTRAST");
        const bool result = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs] fast rasteriser %s\n", result ? "on" : "off (PS2X_GS_FASTRAST=0)");
        return result;
    }
    // Read once at start-up (a plain global: no initialisation guard on the hot paths).
    const bool g_enabled = readEnabled();

    inline bool enabled()
    {
        return g_enabled;
    }

    // One row of a 32-bit-layout buffer (PixelStorageTraits::Address with y fixed).
    struct Row32
    {
        const uint16_t *table;
        uint32_t pageRow;

        // Pixel index (in 32-bit units) of column x.
        [[msvc::forceinline]] uint32_t pixel(uint32_t x) const
        {
            return (pageRow + x / 64u) * 2048u + table[x % 64u];
        }
        // Byte address of a 32-bit pixel (masked like PixelStorageTraits::Read/Write).
        [[msvc::forceinline]] uint32_t byteAddr(uint32_t x) const
        {
            return (pixel(x) * 4u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        }
    };

    [[msvc::forceinline]] inline Row32 row32(const PageTable32 &table, uint32_t block, uint32_t bw, uint32_t y)
    {
        return {&table[block % 32u][y % 32u][0], block / 32u + (y / 32u) * bw};
    }

    // claude-gstitle switches (PS2X_GS_TITLE_FAST=0 turns them off). Read once at startup.
    inline const bool g_titleFast = []
    {
            const char *v = std::getenv("PS2X_GS_TITLE_FAST");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-title] inline palette-alpha reads and parallel T8H/T4H uploads %s\n",
                         enabled ? "on" : "off (PS2X_GS_TITLE_FAST=0)");
        return enabled;
    }();
    inline bool titleFast()
    {
        return g_titleFast;
    }

    // claude-titletri: fast T4HH/T4HL sampling (PS2X_GS_T4_FAST=0 turns it off).
    inline const bool g_t4Fast = []
    {
        const char *v = std::getenv("PS2X_GS_T4_FAST");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-t4] fast T4HH/T4HL sampling %s\n", enabled ? "on" : "off (PS2X_GS_T4_FAST=0)");
        return enabled;
    }();

    inline uint32_t load32(const uint8_t *p)
    {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return v;
    }

    inline void store32(uint8_t *p, uint32_t v)
    {
        std::memcpy(p, &v, 4);
    }
}

namespace fastras
{
    // WritePixel for a 32-bit-layout frame buffer (CT32/CT24) and Z buffer
    // (Z32/Z24, or no depth test), expression for expression, with the frame
    // and Z addresses computed once per pixel. beginRow(y) before each row.
    // Inlined copies of wrapTextureCoordinate, passesAlphaTest, classifyAlphaTest.
    __forceinline int wrapCoord(int coordinate,
                              int textureSize,
                              uint8_t mode,
                              uint16_t regionMin,
                              uint16_t regionMax)
    {
        switch (mode & 0x3u)
        {
        case 0: // REPEAT
            return static_cast<int>(static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(textureSize - 1));
        case 1: // CLAMP
            return clampInt(coordinate, 0, textureSize - 1);
        case 2: // REGION_CLAMP
            return std::min(std::max(coordinate, static_cast<int>(regionMin)), static_cast<int>(regionMax));
        case 3: // REGION_REPEAT
            return static_cast<int>((static_cast<uint32_t>(coordinate) & static_cast<uint32_t>(regionMin)) | static_cast<uint32_t>(regionMax));
        default:
            return coordinate;
        }
    }

    __forceinline bool alphaPasses(uint64_t testReg, uint8_t alpha)
    {
        if ((testReg & 0x1u) == 0u)
            return true;

        const uint8_t atst = static_cast<uint8_t>((testReg >> 1) & 0x7u);
        const uint8_t aref = static_cast<uint8_t>((testReg >> 4) & 0xFFu);

        switch (atst)
        {
        case 0:
            return false;
        case 1:
            return true;
        case 2:
            return alpha < aref;
        case 3:
            return alpha <= aref;
        case 4:
            return alpha == aref;
        case 5:
            return alpha >= aref;
        case 6:
            return alpha > aref;
        case 7:
            return alpha != aref;
        default:
            return true;
        }
    }

    __forceinline PixelWriteMask alphaWriteMask(uint64_t testReg, uint8_t alpha, uint8_t framePsm)
    {
        const bool pass = alphaPasses(testReg, alpha);
        if (pass)
            return {};

        // TEST.AFAIL controls what happens when the alpha comparison fails.
        switch (static_cast<uint8_t>((testReg >> 12) & 0x3u))
        {
        case 1: // FB_ONLY
            return {true, true, false};
        case 2: // ZB_ONLY
            return {false, false, true};
        case 3: // RGB_ONLY
            // RGB_ONLY is only distinct for RGBA32. The GS treats it as
            // FB_ONLY for RGB24 and RGBA16 framebuffers.
            if (framePsm == GS_PSM_CT32)
                return {true, false, false};
            return {true, true, false};
        case 0: // KEEP
        default:
            return {false, false, false};
        }
    }

    template <bool kFb24, bool kZ24>
    struct PixelWriter
    {
        static constexpr uint8_t kFpsm = kFb24 ? GS_PSM_CT24 : GS_PSM_CT32;

        uint8_t *vram = nullptr;
        const GSDrawState *state = nullptr;
        uint64_t testReg = 0;
        bool depthTestEnabled = false;
        uint32_t ztestMethod = 1;
        bool depthWriteEnabled = false;
        uint32_t fbmsk = 0;
        bool abe = false, fge = false, pabe = false, dateBit = false, datm = false, fbaOr = false;
        uint8_t asel = 0, bsel = 0, csel = 0, dsel = 0, fix = 0;
        uint8_t fogR = 0, fogG = 0, fogB = 0;
        uint32_t fbp = 0, zbp = 0, fbw = 1;
        int sx0 = 0, sx1 = 0, sy0 = 0, sy1 = 0;
        Row32 fbRow{}, zRow{};
        bool rowInScissor = false;

        void init(const GSDrawState &s, uint8_t *v)
        {
            const auto &ctx = s.context;
            vram = v;
            state = &s;
            testReg = ctx.test;
            depthTestEnabled = (testReg & (1ull << 16)) != 0u;
            ztestMethod = static_cast<uint32_t>((testReg >> 17) & 3u);
            depthWriteEnabled = depthTestEnabled && !ctx.zbuf.zmask;
            fbmsk = ctx.frame.fbmsk;
            abe = s.prim.abe;
            fge = s.prim.fge;
            pabe = s.pabe;
            dateBit = ((testReg >> 14) & 0x1u) != 0u;
            datm = ((testReg >> 15) & 0x1u) != 0u;
            fbaOr = (ctx.fba & 0x1ull) != 0ull && !kFb24;
            const uint64_t alphaReg = ctx.alpha;
            asel = alphaReg & 3;
            bsel = (alphaReg >> 2) & 3;
            csel = (alphaReg >> 4) & 3;
            dsel = (alphaReg >> 6) & 3;
            fix = static_cast<uint8_t>((alphaReg >> 32) & 0xFF);
            fogR = s.fogR;
            fogG = s.fogG;
            fogB = s.fogB;
            fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
            zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
            fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
            sx0 = ctx.scissor.x0;
            sx1 = ctx.scissor.x1;
            sy0 = ctx.scissor.y0;
            sy1 = ctx.scissor.y1;
        }

        __forceinline void beginRow(int y)
        {
            rowInScissor = !(y < sy0 || y > sy1);
            fbRow = row32(g_pageC32, fbp, fbw, static_cast<uint32_t>(y));
            zRow = row32(g_pageZ32, zbp, fbw, static_cast<uint32_t>(y));
        }

        __forceinline uint32_t zAddr(int x) const
        {
            return zRow.byteAddr(static_cast<uint32_t>(x));
        }

        // The depth comparison (ZTST GEQUAL/GREATER); true when the pixel survives.
        __forceinline bool depthPasses(uint32_t z, uint32_t zByteAddr) const
        {
            uint32_t storedZ = load32(vram + zByteAddr);
            if constexpr (kZ24)
                storedZ &= 0x00FFFFFFu;
            return !(z < storedZ || (ztestMethod == 3u && z == storedZ));
        }

        __forceinline void write(int x, uint32_t zByteAddr, uint32_t z, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t fog, bool depthAlreadyTested)
        {
            if (!rowInScissor || x < sx0 || x > sx1)
                return;
            if (fge)
            {
                const uint32_t inverseFog = 255u - fog;
                r = static_cast<uint8_t>(((static_cast<uint32_t>(fog) * r) >> 8) + ((inverseFog * fogR) >> 8));
                g = static_cast<uint8_t>(((static_cast<uint32_t>(fog) * g) >> 8) + ((inverseFog * fogG) >> 8));
                b = static_cast<uint8_t>(((static_cast<uint32_t>(fog) * b) >> 8) + ((inverseFog * fogB) >> 8));
            }

            const PixelWriteMask writeMask = alphaWriteMask(testReg, a, kFpsm);
            if (!(writeMask.writeRgb || writeMask.writeAlpha || writeMask.writeDepth))
                return;

            const bool preserveDestinationAlpha = !kFb24 && writeMask.writeRgb && !writeMask.writeAlpha;
            const bool destinationAlphaTestNeedsRead = dateBit && !kFb24;
            const bool frmw = destinationAlphaTestNeedsRead || ((writeMask.writeRgb || writeMask.writeAlpha) && (fbmsk != 0 || abe || preserveDestinationAlpha));
            const uint32_t fbAddr = fbRow.byteAddr(static_cast<uint32_t>(x));

            uint32_t rawFramebufferPixel = 0;
            uint32_t fbrgba = 0;
            if (frmw)
            {
                rawFramebufferPixel = load32(vram + fbAddr);
                if constexpr (kFb24)
                {
                    rawFramebufferPixel &= 0x00FFFFFFu;
                    fbrgba = rawFramebufferPixel | 0x80000000u;
                }
                else
                {
                    fbrgba = rawFramebufferPixel;
                }
            }

            if constexpr (!kFb24)
            {
                if (dateBit && ((((rawFramebufferPixel >> 31) & 0x1u) != 0u) != datm))
                    return;
            }

            if (depthTestEnabled && !depthAlreadyTested)
            {
                if (ztestMethod == 0u)
                    return;
                if (ztestMethod >= 2u && !depthPasses(z, zByteAddr))
                    return;
            }

            if ((writeMask.writeRgb || writeMask.writeAlpha))
            {
                if (abe)
                {
                    const uint8_t dr = fbrgba & 0xFF;
                    const uint8_t dg = (fbrgba >> 8) & 0xFF;
                    const uint8_t db = (fbrgba >> 16) & 0xFF;
                    const uint8_t da = (fbrgba >> 24) & 0xFF;
                    if (!(pabe && (a & 0x80u) == 0u))
                    {
                        auto pickRGB = [&](uint8_t sel, int cs, int cd) -> int
                        {
                            if (sel == 0)
                                return cs;
                            if (sel == 1)
                                return cd;
                            return 0;
                        };
                        const int cAlpha = (csel == 0) ? a : (csel == 1) ? da
                                                                         : fix;
                        r = clampU8(((pickRGB(asel, r, dr) - pickRGB(bsel, r, dr)) * cAlpha >> 7) + pickRGB(dsel, r, dr));
                        g = clampU8(((pickRGB(asel, g, dg) - pickRGB(bsel, g, dg)) * cAlpha >> 7) + pickRGB(dsel, g, dg));
                        b = clampU8(((pickRGB(asel, b, db) - pickRGB(bsel, b, db)) * cAlpha >> 7) + pickRGB(dsel, b, db));
                    }
                }

                if (writeMask.writeAlpha && fbaOr)
                    a = static_cast<uint8_t>(a | 0x80u);

                uint32_t out = pack32(r, g, b, a);
                if (fbmsk != 0)
                    out = (out & ~fbmsk) | (fbrgba & fbmsk);
                if (preserveDestinationAlpha)
                    out = (out & 0x00FFFFFFu) | (fbrgba & 0xFF000000u);

                uint8_t *const fbPtr = vram + fbAddr;
                if constexpr (kFb24)
                    out = (load32(fbPtr) & 0xFF000000u) | (out & 0x00FFFFFFu);
                store32(fbPtr, out);
            }

            if (depthTestEnabled && writeMask.writeDepth && depthWriteEnabled)
            {
                uint8_t *const zPtr = vram + zByteAddr;
                uint32_t outZ = z;
                if constexpr (kZ24)
                    outZ = (load32(zPtr) & 0xFF000000u) | (outZ & 0x00FFFFFFu);
                store32(zPtr, outZ);
            }
        }
    };

    // bilinearRgba, inlined.
    __forceinline uint32_t bilinear(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, float fx, float fy)
    {
        // (the lambda of bilinearRgba as a macro: MSVC kept the lambda out of line)
        const __m128i zero = _mm_setzero_si128();
#define FASTRAS_TO_FLOATS(c) _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(static_cast<int>(c)), zero), zero))
        const __m128 f00 = FASTRAS_TO_FLOATS(c00);
        const __m128 f10 = FASTRAS_TO_FLOATS(c10);
        const __m128 f01 = FASTRAS_TO_FLOATS(c01);
        const __m128 f11 = FASTRAS_TO_FLOATS(c11);
#undef FASTRAS_TO_FLOATS
        const __m128 vfx = _mm_set1_ps(fx);
        const __m128 vfy = _mm_set1_ps(fy);
        const __m128 top = _mm_add_ps(f00, _mm_mul_ps(_mm_sub_ps(f10, f00), vfx));
        const __m128 bottom = _mm_add_ps(f01, _mm_mul_ps(_mm_sub_ps(f11, f01), vfx));
        const __m128 res = _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bottom, top), vfy));
        const __m128d half = _mm_set1_pd(0.5);
        // floor(x + 0.5) == truncation for x > -0.5; the lerp of 0..255 values
        // never goes below that, so this matches std::lround as before.
        const __m128d lo = _mm_add_pd(_mm_cvtps_pd(res), half);
        const __m128d hi = _mm_add_pd(_mm_cvtps_pd(_mm_movehl_ps(res, res)), half);
        const __m128i ilo = _mm_cvttpd_epi32(lo); // lanes 0,1 in the low 64 bits
        const __m128i ihi = _mm_cvttpd_epi32(hi);
        const __m128i i32 = _mm_unpacklo_epi64(ilo, ihi);
        const __m128i i16 = _mm_packs_epi32(i32, i32);
        const __m128i u8 = _mm_packus_epi16(i16, i16); // clamps to 0..255 like clampU8
        return static_cast<uint32_t>(_mm_cvtsi128_si32(u8));
    }

    // combineTexture, inlined into the fast paths.
    __forceinline TextureCombineResult combine(const GSTex0Reg &tex,
                                        uint8_t vr,
                                        uint8_t vg,
                                        uint8_t vb,
                                        uint8_t va,
                                        uint8_t tr,
                                        uint8_t tg,
                                        uint8_t tb,
                                        uint8_t ta)
    {
        const bool textureHasAlpha = tex.tcc != 0u;
        TextureCombineResult out{tr, tg, tb, textureHasAlpha ? ta : va};

        switch (tex.tfx)
        {
        case 0: // MODULATE
            out.r = clampU8((tr * vr) >> 7);
            out.g = clampU8((tg * vg) >> 7);
            out.b = clampU8((tb * vb) >> 7);
            out.a = textureHasAlpha ? clampU8((ta * va) >> 7) : va;
            break;
        case 1: // DECAL
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        case 2: // HIGHLIGHT
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? clampU8(ta + va) : va;
            break;
        case 3: // HIGHLIGHT2
            out.r = clampU8(((tr * vr) >> 7) + va);
            out.g = clampU8(((tg * vg) >> 7) + va);
            out.b = clampU8(((tb * vb) >> 7) + va);
            out.a = textureHasAlpha ? ta : va;
            break;
        default:
            out.r = tr;
            out.g = tg;
            out.b = tb;
            out.a = textureHasAlpha ? ta : va;
            break;
        }

        return out;
    }

    // SampleTexture for T8H (kTex 2), CT32 (kTex 3) and CT24 (kTex 4) textures, expression for
    // expression. cache == nullptr reads VRAM directly (parallel runs); else
    // every texel goes through the serial page cache exactly as before.
    template <int kTex, class Palette>
    struct Sampler
    {
        const uint8_t *vram;
        GSMem::TexturePageCache *cache;
        Palette &palette;
        int texW, texH;
        uint8_t wrapU, wrapV;
        uint16_t minU, maxU, minV, maxV;
        bool fst, linear;
        uint32_t tbp, tbw;
        bool aem;
        uint8_t ta0;

        Sampler(const GSDrawState &state, const uint8_t *v, GSMem::TexturePageCache *c, Palette &p)
            : vram(v), cache(c), palette(p)
        {
            const auto &ctx = state.context;
            texW = state.textureWidth;
            texH = state.textureHeight;
            const uint64_t clamp = ctx.clamp;
            wrapU = static_cast<uint8_t>(clamp & 0x3u);
            wrapV = static_cast<uint8_t>((clamp >> 2) & 0x3u);
            minU = static_cast<uint16_t>((clamp >> 4) & 0x3FFu);
            maxU = static_cast<uint16_t>((clamp >> 14) & 0x3FFu);
            minV = static_cast<uint16_t>((clamp >> 24) & 0x3FFu);
            maxV = static_cast<uint16_t>((clamp >> 34) & 0x3FFu);
            fst = state.prim.fst;
            linear = state.linearFilter;
            tbp = ctx.tex0.tbp0;
            tbw = ctx.tex0.tbw;
            aem = state.texa.aem;
            ta0 = state.texa.ta0;
        }

        __forceinline const uint8_t *bytes(uint32_t byteAddr) const
        {
            return cache ? cache->Resolve(vram, byteAddr) : vram + byteAddr;
        }

        __forceinline uint32_t point(int sampleU, int sampleV) const
        {
            const uint32_t pixel = row32(g_pageC32, tbp, tbw, static_cast<uint32_t>(sampleV)).pixel(static_cast<uint32_t>(sampleU));
            if constexpr (kTex == 2)
                return palette(*bytes((pixel * 4u + 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u)));
            else if constexpr (kTex == 5 || kTex == 6)
            {
                const uint8_t hi = *bytes((pixel * 4u + 3u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u));
                return palette(static_cast<uint8_t>(kTex == 5 ? (hi >> 4) : (hi & 0x0Fu)));
            }
            else if constexpr (kTex == 4)
            {
                // CT24: ReadCT24 (low 24 bits) then applyTexa's CT24 alpha.
                const uint32_t rgb = load32(bytes((pixel * 4u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u))) & 0x00FFFFFFu;
                const uint8_t a = (aem && rgb == 0u) ? 0u : ta0;
                return rgb | (static_cast<uint32_t>(a) << 24);
            }
            else
                return load32(bytes((pixel * 4u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u)));
        }

        __forceinline uint32_t sample(float s, float t, float q, uint16_t u, uint16_t v) const
        {
            float texUf, texVf;
            if (fst)
            {
                texUf = static_cast<float>(u) / 16.0f;
                texVf = static_cast<float>(v) / 16.0f;
            }
            else
            {
                const float invQ = 1.0f / fabsQ(q);
                texUf = s * invQ * static_cast<float>(texW);
                texVf = t * invQ * static_cast<float>(texH);
            }
            if (!linear)
                return point(wrapCoord(static_cast<int>(texUf), texW, wrapU, minU, maxU),
                             wrapCoord(static_cast<int>(texVf), texH, wrapV, minV, maxV));

            const float sampleU = texUf - 0.5f;
            const float sampleV = texVf - 0.5f;
            const int u0 = static_cast<int>(std::floor(sampleU));
            const int v0 = static_cast<int>(std::floor(sampleV));
            const int u1 = u0 + 1;
            const int v1 = v0 + 1;
            const float fx = sampleU - static_cast<float>(u0);
            const float fy = sampleV - static_cast<float>(v0);

            const int x0 = wrapCoord(u0, texW, wrapU, minU, maxU);
            const int x1 = wrapCoord(u1, texW, wrapU, minU, maxU);
            const int y0 = wrapCoord(v0, texH, wrapV, minV, maxV);
            const int y1 = wrapCoord(v1, texH, wrapV, minV, maxV);
            const uint32_t c00 = point(x0, y0);
            const uint32_t c10 = x1 == x0 ? c00 : point(x1, y0);
            const uint32_t c01 = y1 == y0 ? c00 : point(x0, y1);
            const uint32_t c11 = x1 == x0 ? c01 : (y1 == y0 ? c10 : point(x1, y1));
            return bilinear(c00, c10, c01, c11, fx, fy);
        }
    };

    // Calls f(fb24Tag, z24Tag, texTag) with compile-time tags for the given
    // frame/Z formats and texture kind (0 none, 1 SampleTexture, 2 T8H, 3 CT32, 4 CT24,
    // 5 T4HH, 6 T4HL).
    template <class F>
    __forceinline void dispatch(uint32_t fpsm, uint32_t zpsm, int texKind, F &&f)
    {
        using T = std::true_type;
        using Fa = std::false_type;
        auto withTex = [&](auto fbTag, auto zTag)
        {
            switch (texKind)
            {
            case 0: f(fbTag, zTag, std::integral_constant<int, 0>{}); break;
            case 1: f(fbTag, zTag, std::integral_constant<int, 1>{}); break;
            case 2: f(fbTag, zTag, std::integral_constant<int, 2>{}); break;
            case 4: f(fbTag, zTag, std::integral_constant<int, 4>{}); break;
            case 5: f(fbTag, zTag, std::integral_constant<int, 5>{}); break;
            case 6: f(fbTag, zTag, std::integral_constant<int, 6>{}); break;
            default: f(fbTag, zTag, std::integral_constant<int, 3>{}); break;
            }
        };
        const bool z24 = zpsm == GS_PSM_Z24;
        if (fpsm == GS_PSM_CT24)
        {
            if (z24) withTex(T{}, T{});
            else withTex(T{}, Fa{});
        }
        else
        {
            if (z24) withTex(Fa{}, T{});
            else withTex(Fa{}, Fa{});
        }
    }

    inline int textureKind(const GSDrawState &state)
    {
        if (!state.prim.tme)
            return 0;
        const uint8_t psm = state.context.tex0.psm;
        if (g_t4Fast && psm == GS_PSM_T4HH)
            return 5;
        if (g_t4Fast && psm == GS_PSM_T4HL)
            return 6;
        return psm == GS_PSM_T8H ? 2 : psm == GS_PSM_CT32 ? 3 : psm == GS_PSM_CT24 ? 4 : 1;
    }

    // Frame and Z formats the fast paths handle (Z only matters with ZTE).
    inline bool formatsSupported(const GSDrawState &state)
    {
        const auto &ctx = state.context;
        const bool depthTestEnabled = (ctx.test & (1ull << 16)) != 0u;
        const uint32_t fpsm = ctx.frame.psm;
        const uint32_t zpsm = ctx.zbuf.psm;
        return (fpsm == GS_PSM_CT32 || fpsm == GS_PSM_CT24) &&
               (!depthTestEnabled || zpsm == GS_PSM_Z32 || zpsm == GS_PSM_Z24);
    }
}

// ---- claude-titlesimd: 8-wide (AVX2) triangle spans ------------------------------------------
// drawTriangleFast's per-pixel work for 8 neighbouring pixels of a row at a time, with the same
// arithmetic in the same order (no FMA; the same float, double and integer conversions), so the
// output is bit-identical. Used only in parallel runs (VRAM read directly, no page cache). Anything
// it does not cover returns false before drawing and the scalar loop draws the triangle as before.
// PS2X_GS_SIMD_TRI=0 turns it off; PS2X_GS_SIMD_STATS=1 prints how many triangles took it.
namespace fastras
{
    inline const bool g_simdTriSetting = []
    {
        const char *v = std::getenv("PS2X_GS_SIMD_TRI");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-simd] 8-wide triangle spans %s\n", enabled ? "on" : "off (PS2X_GS_SIMD_TRI=0)");
        return enabled;
    }();

    inline const bool g_simdStats = []
    {
        const char *v = std::getenv("PS2X_GS_SIMD_STATS");
        return v && v[0] == '1';
    }();

    // Why a triangle did not take the 8-wide path (PS2X_GS_SIMD_STATS=1).
    enum SimdReason
    {
        kSimdDrawn,
        kSimdSerial,
        kSimdGeneric,
        kSimdAfail,
        kSimdZRange,
        kSimdBufRange,
        kSimdFbZOverlap,
        kSimdTexOverlap,
        kSimdReasonCount
    };
    inline std::atomic<uint64_t> g_simdCounts[kSimdReasonCount];

    inline void simdCount(int reason)
    {
        if (!g_simdStats)
            return;
        static std::atomic<uint64_t> s_total{0};
        g_simdCounts[reason].fetch_add(1u, std::memory_order_relaxed);
        if (((s_total.fetch_add(1u, std::memory_order_relaxed) + 1u) & 0x1FFFu) == 0u)
        {
            std::fprintf(stderr, "[gs-simd] drawn=%llu serial=%llu generic=%llu zrange=%llu bufrange=%llu fbz=%llu tex=%llu\n",
                         static_cast<unsigned long long>(g_simdCounts[kSimdDrawn].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdSerial].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdGeneric].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdZRange].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdBufRange].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdFbZOverlap].load()),
                         static_cast<unsigned long long>(g_simdCounts[kSimdTexOverlap].load()));
        }
    }

    // PSMCT32/PSMZ32 page swizzle as bit arithmetic, one table per 3-bit group (indexed with
    // permutevar8x32, which uses the low 3 bits of each lane):
    //   table[b][y][x] = b*64 + kSwzCY[y&7] + kSwzBY[(y>>3)&3] + kSwzCX[x&7] + kSwzBX[(x>>3)&7]
    // and for Z32 kSwzBX ^ 1024, kSwzBY ^ 512 (block id ^ 24). Checked against g_pageC32 and
    // g_pageZ32 once; on a mismatch the 8-wide path stays off.
    alignas(32) constexpr int32_t kSwzCX[8] = {0, 1, 4, 5, 8, 9, 12, 13};
    alignas(32) constexpr int32_t kSwzBX[8] = {0, 64, 256, 320, 1024, 1088, 1280, 1344};
    alignas(32) constexpr int32_t kSwzCY[8] = {0, 2, 16, 18, 32, 34, 48, 50};
    alignas(32) constexpr int32_t kSwzBY[8] = {0, 128, 512, 640, 0, 128, 512, 640};

    inline bool simdTablesMatch()
    {
        for (uint32_t b = 0; b < 32u; ++b)
            for (uint32_t y = 0; y < 32u; ++y)
                for (uint32_t x = 0; x < 64u; ++x)
                {
                    const uint32_t yc = static_cast<uint32_t>(kSwzCY[y & 7u]);
                    const uint32_t xc = static_cast<uint32_t>(kSwzCX[x & 7u]);
                    const uint32_t by = static_cast<uint32_t>(kSwzBY[(y >> 3) & 3u]);
                    const uint32_t bx = static_cast<uint32_t>(kSwzBX[(x >> 3) & 7u]);
                    const uint32_t c = b * 64u + yc + by + xc + bx;
                    const uint32_t z = b * 64u + yc + (by ^ 512u) + xc + (bx ^ 1024u);
                    if (g_pageC32[b][y][x] != c || g_pageZ32[b][y][x] != z)
                        return false;
                }
        return true;
    }

    inline bool simdTri()
    {
        static const bool s_ok = []
        {
            if (!g_simdTriSetting)
                return false;
            const bool ok = simdTablesMatch();
            if (!ok)
                std::fprintf(stderr, "[gs-simd] swizzle check failed: 8-wide spans off\n");
            return ok;
        }();
        return s_ok;
    }

    // drawTriangleFast's setup values (computed there, passed as they are).
    struct TriSetup
    {
        int minX, maxX, minY, maxY;
        float fx0, fy0, fx1, fy1, fx2, fy2;
        float winding, invAbsDenom, absDenom;
        double spanScale, dw0dx, dw1dx, dw2dx;
        bool rasterSpan;
        uint32_t ztestMethod;
    };

    // Byte range [lo, hi) a 32-bit-layout buffer can touch for x <= x1 and y in [y0, y1]: whole
    // pages, plus the next page when the base is not page-aligned (table[b] entries reach
    // (b + 31) * 64 + 63 pixels). False when it could wrap past the end of VRAM.
    inline bool bufferRange(uint32_t baseBlock, uint32_t bw, uint32_t x1, uint32_t y0, uint32_t y1, uint64_t &lo, uint64_t &hi)
    {
        const uint64_t page = baseBlock >> 5;
        lo = (page + static_cast<uint64_t>(y0 >> 5) * bw) * 8192u;
        hi = (page + static_cast<uint64_t>(y1 >> 5) * bw + (x1 >> 6) + ((baseBlock & 31u) != 0u ? 2u : 1u)) * 8192u;
        return hi <= GSMem::MEMORY_SIZE;
    }

    __forceinline __m256i swz(__m256i lut, __m256i idx)
    {
        return _mm256_permutevar8x32_epi32(lut, idx);
    }

    // One channel of bilinear() for 8 pixels. bilinear() rounds with trunc(double(res) + 0.5) and
    // saturates to 0..255; floor(res) + (res - floor(res) >= 0.5) is the same value (the
    // subtraction is exact for res >= 0, and every res < 0, NaN or >= 2^31 ends up 0 or 255 the
    // same way after the clamp).
    template <int kSh>
    __forceinline __m256i bilinearChannel(__m256i c00, __m256i c10, __m256i c01, __m256i c11, __m256 fx, __m256 fy)
    {
        const __m256i m = _mm256_set1_epi32(255);
        const __m256 f00 = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(c00, kSh), m));
        const __m256 f10 = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(c10, kSh), m));
        const __m256 f01 = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(c01, kSh), m));
        const __m256 f11 = _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srli_epi32(c11, kSh), m));
        const __m256 top = _mm256_add_ps(f00, _mm256_mul_ps(_mm256_sub_ps(f10, f00), fx));
        const __m256 bottom = _mm256_add_ps(f01, _mm256_mul_ps(_mm256_sub_ps(f11, f01), fx));
        const __m256 res = _mm256_add_ps(top, _mm256_mul_ps(_mm256_sub_ps(bottom, top), fy));
        const __m256 fl = _mm256_floor_ps(res);
        const __m256i up = _mm256_and_si256(_mm256_castps_si256(_mm256_cmp_ps(_mm256_sub_ps(res, fl), _mm256_set1_ps(0.5f), _CMP_GE_OQ)),
                                            _mm256_set1_epi32(1));
        const __m256i v = _mm256_add_epi32(_mm256_cvttps_epi32(fl), up);
        return _mm256_min_epi32(_mm256_max_epi32(v, _mm256_setzero_si256()), m);
    }

    template <bool kFb24, bool kZ24, int kTex, class Palette>
    __declspec(noinline) bool drawTriangleSimd(const TriSetup &su, const GSDrawState &state,
                                               const GSVertex &v0, const GSVertex &v1, const GSVertex &v2,
                                               uint8_t *vram, Palette &palette)
    {
        const auto &ctx = state.context;
        const uint64_t testReg = ctx.test;
        const bool ate = (testReg & 0x1u) != 0u;
        const uint32_t atst = static_cast<uint32_t>((testReg >> 1) & 0x7u);
        const int aref = static_cast<int>((testReg >> 4) & 0xFFu);
        const uint32_t afail = static_cast<uint32_t>((testReg >> 12) & 0x3u);
        // PS2X_GS_SIMD_STATS=1: count the reason and describe the first fallbacks.
        auto fallback = [&](int reason, const char *why) [[msvc::noinline]]
        {
            simdCount(reason);
            if (!g_simdStats)
                return;
            static std::atomic<int> s_notes{0};
            if (s_notes.fetch_add(1, std::memory_order_relaxed) >= 16)
                return;
            std::fprintf(stderr, "[gs-simd] fallback %s: fbp=%u fbw=%u fpsm=%u zbp=%u zpsm=%u test=%llx zmsk=%u tbp=%u tbw=%u tex=%dx%d clamp=%llx x=%d..%d y=%d..%d\n",
                         why, static_cast<unsigned>(ctx.frame.fbp), static_cast<unsigned>(ctx.frame.fbw), static_cast<unsigned>(ctx.frame.psm),
                         static_cast<unsigned>(ctx.zbuf.zbp), static_cast<unsigned>(ctx.zbuf.psm), static_cast<unsigned long long>(ctx.test),
                         static_cast<unsigned>(ctx.zbuf.zmask), static_cast<unsigned>(ctx.tex0.tbp0), static_cast<unsigned>(ctx.tex0.tbw),
                         static_cast<int>(state.textureWidth), static_cast<int>(state.textureHeight), static_cast<unsigned long long>(ctx.clamp),
                         su.minX, su.maxX, su.minY, su.maxY);
        };
        const bool dateOn = !kFb24 && ((testReg >> 14) & 0x1u) != 0u;
        const int datm = static_cast<int>((testReg >> 15) & 0x1u);
        const bool depthTestEnabled = (testReg & (1ull << 16)) != 0u;
        const uint32_t ztst = su.ztestMethod;
        const bool depthRead = ztst >= 2u;
        const bool depthWrite = depthTestEnabled && !ctx.zbuf.zmask;
        const bool zUsed = depthRead || depthWrite;
        if (zUsed)
        {
            // z as uint32 is exact below only while |z| stays under 2^32.
            if (!(v0.z >= 0.0 && v0.z <= 4.2e9) || !(v1.z >= 0.0 && v1.z <= 4.2e9) || !(v2.z >= 0.0 && v2.z <= 4.2e9))
            {
                fallback(kSimdZRange, "zrange");
                return false;
            }
        }

        const int sx0 = ctx.scissor.x0, sx1 = ctx.scissor.x1, sy0 = ctx.scissor.y0, sy1 = ctx.scissor.y1;
        if (su.minX < 0 || su.minY < 0 || su.maxX > 4095 || su.maxY > 4095)
        {
            fallback(kSimdBufRange, "range");
            return false;
        }
        const uint32_t fbpBlock = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        const uint32_t zbpBlock = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
        const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
        uint64_t fbLo = 0, fbHi = 0, zLo = 0, zHi = 0;
        if (!bufferRange(fbpBlock, fbw, static_cast<uint32_t>(su.maxX), static_cast<uint32_t>(su.minY), static_cast<uint32_t>(su.maxY), fbLo, fbHi) ||
            (zUsed && !bufferRange(zbpBlock, fbw, static_cast<uint32_t>(su.maxX), static_cast<uint32_t>(su.minY), static_cast<uint32_t>(su.maxY), zLo, zHi)))
        {
            fallback(kSimdBufRange, "range");
            return false;
        }
        if (zUsed && zLo < fbHi && fbLo < zHi)
        {
            fallback(kSimdFbZOverlap, "fbz");
            return false; // frame and Z share pages: keep the per-pixel order
        }

        // Sampler state (as Sampler's constructor).
        const int texW = static_cast<int>(state.textureWidth);
        const int texH = static_cast<int>(state.textureHeight);
        const uint64_t clampReg = ctx.clamp;
        const uint32_t wrapU = static_cast<uint32_t>(clampReg & 0x3u);
        const uint32_t wrapV = static_cast<uint32_t>((clampReg >> 2) & 0x3u);
        const int minU = static_cast<int>((clampReg >> 4) & 0x3FFu);
        const int maxU = static_cast<int>((clampReg >> 14) & 0x3FFu);
        const int minV = static_cast<int>((clampReg >> 24) & 0x3FFu);
        const int maxV = static_cast<int>((clampReg >> 34) & 0x3FFu);
        const bool fst = state.prim.fst;
        const bool linear = state.linearFilter;
        const uint32_t tbp = ctx.tex0.tbp0;
        const uint32_t tbw = ctx.tex0.tbw;
        if constexpr (kTex != 0)
        {
            uint64_t tLo = 0, tHi = 0;
            const uint32_t uMax = wrapU >= 2u ? 1023u : static_cast<uint32_t>(texW - 1);
            const uint32_t vMax = wrapV >= 2u ? 1023u : static_cast<uint32_t>(texH - 1);
            if (texW <= 0 || texH <= 0 || !bufferRange(tbp, tbw, uMax, 0u, vMax, tLo, tHi))
            {
                fallback(kSimdBufRange, "range");
                return false;
            }
            // Texels read after this triangle wrote them must be read in pixel order; T8H/T4H only
            // read the top byte, which CT24/Z24 writes keep.
            constexpr bool kTopByte = kTex == 2 || kTex == 5 || kTex == 6;
            const bool fbHits = !(kTopByte && kFb24) && tLo < fbHi && fbLo < tHi;
            const bool zHits = depthWrite && !(kTopByte && kZ24) && tLo < zHi && zLo < tHi;
            if (fbHits || zHits)
            {
                fallback(kSimdTexOverlap, "tex");
                return false;
            }
        }
        simdCount(kSimdDrawn);

        // Palette: T4 decodes its 16 entries up front; T8H decodes all 256 for big triangles and
        // otherwise looks each texel up through the lazy cache.
        alignas(32) uint32_t pal[256];
        bool palAll = false;
        __m256i pal16lo = _mm256_setzero_si256(), pal16hi = _mm256_setzero_si256();
        if constexpr (kTex == 5 || kTex == 6)
        {
            for (uint32_t i = 0; i < 16u; ++i)
                pal[i] = palette(static_cast<uint8_t>(i));
            pal16lo = _mm256_load_si256(reinterpret_cast<const __m256i *>(pal));
            pal16hi = _mm256_load_si256(reinterpret_cast<const __m256i *>(pal + 8));
        }
        else if constexpr (kTex == 2)
        {
            const float rows = static_cast<float>(t_rowCount > 1u ? t_rowCount : 1u);
            if (su.absDenom * 0.5f >= 384.0f * rows)
            {
                for (uint32_t i = 0; i < 256u; ++i)
                    pal[i] = palette(static_cast<uint8_t>(i));
                palAll = true;
            }
        }

        const bool iip = state.prim.iip;
        const bool fge = state.prim.fge;
        const bool abe = state.prim.abe;
        const bool pabe = state.pabe;
        const uint32_t fbmsk = ctx.frame.fbmsk;
        const bool fbaOr = !kFb24 && (ctx.fba & 0x1ull) != 0ull;
        const uint64_t alphaReg = ctx.alpha;
        const uint32_t asel = static_cast<uint32_t>(alphaReg & 3u);
        const uint32_t bsel = static_cast<uint32_t>((alphaReg >> 2) & 3u);
        const uint32_t csel = static_cast<uint32_t>((alphaReg >> 4) & 3u);
        const uint32_t dsel = static_cast<uint32_t>((alphaReg >> 6) & 3u);
        const uint32_t tfx = ctx.tex0.tfx;
        const bool tcc = ctx.tex0.tcc != 0u;
        const bool aem = state.texa.aem;
        const uint32_t ta0 = state.texa.ta0;

        const __m256i iota = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
        const __m256i izero = _mm256_setzero_si256();
        const __m256i ione = _mm256_set1_epi32(1);
        const __m256i allOnes = _mm256_set1_epi32(-1);
        const __m256i i255 = _mm256_set1_epi32(255);
        const __m256i signBit = _mm256_set1_epi32(static_cast<int>(0x80000000u));
        const __m256i memMask = _mm256_set1_epi32(static_cast<int>(GSMem::MEMORY_SIZE - 4u));
        const __m256i lutCX = _mm256_load_si256(reinterpret_cast<const __m256i *>(kSwzCX));
        const __m256i lutBX = _mm256_load_si256(reinterpret_cast<const __m256i *>(kSwzBX));
        const __m256i lutCY = _mm256_load_si256(reinterpret_cast<const __m256i *>(kSwzCY));
        const __m256i lutBY = _mm256_load_si256(reinterpret_cast<const __m256i *>(kSwzBY));
        const __m256i lutBXz = _mm256_xor_si256(lutBX, _mm256_set1_epi32(1024));
        const __m256 eps = _mm256_set1_ps(-1.0e-4f);
        const __m256 one = _mm256_set1_ps(1.0f);
        const __m256 half = _mm256_set1_ps(0.5f);
        const __m256 a0 = _mm256_set1_ps(su.fy1 - su.fy2);
        const __m256 a1 = _mm256_set1_ps(su.fy2 - su.fy0);
        const __m256 vfx2 = _mm256_set1_ps(su.fx2);
        const __m256 wind = _mm256_set1_ps(su.winding);
        const __m256 inv = _mm256_set1_ps(su.invAbsDenom);
        const __m256d z0 = _mm256_set1_pd(v0.z), z1 = _mm256_set1_pd(v1.z), z2 = _mm256_set1_pd(v2.z);
        const __m256d halfD = _mm256_set1_pd(0.5), zeroD = _mm256_setzero_pd();
        const __m256d two31 = _mm256_set1_pd(2147483648.0), two32 = _mm256_set1_pd(4294967296.0);
        const __m256 cr0 = _mm256_set1_ps(static_cast<float>(v0.r)), cr1 = _mm256_set1_ps(static_cast<float>(v1.r)), cr2 = _mm256_set1_ps(static_cast<float>(v2.r));
        const __m256 cg0 = _mm256_set1_ps(static_cast<float>(v0.g)), cg1 = _mm256_set1_ps(static_cast<float>(v1.g)), cg2 = _mm256_set1_ps(static_cast<float>(v2.g));
        const __m256 cb0 = _mm256_set1_ps(static_cast<float>(v0.b)), cb1 = _mm256_set1_ps(static_cast<float>(v1.b)), cb2 = _mm256_set1_ps(static_cast<float>(v2.b));
        const __m256 ca0 = _mm256_set1_ps(static_cast<float>(v0.a)), ca1 = _mm256_set1_ps(static_cast<float>(v1.a)), ca2 = _mm256_set1_ps(static_cast<float>(v2.a));
        const __m256 cu0 = _mm256_set1_ps(static_cast<float>(v0.u)), cu1 = _mm256_set1_ps(static_cast<float>(v1.u)), cu2 = _mm256_set1_ps(static_cast<float>(v2.u));
        const __m256 cv0 = _mm256_set1_ps(static_cast<float>(v0.v)), cv1 = _mm256_set1_ps(static_cast<float>(v1.v)), cv2 = _mm256_set1_ps(static_cast<float>(v2.v));
        const __m256 cs0 = _mm256_set1_ps(v0.s), cs1 = _mm256_set1_ps(v1.s), cs2 = _mm256_set1_ps(v2.s);
        const __m256 ct0 = _mm256_set1_ps(v0.t), ct1 = _mm256_set1_ps(v1.t), ct2 = _mm256_set1_ps(v2.t);
        const __m256 cq0 = _mm256_set1_ps(v0.q), cq1 = _mm256_set1_ps(v1.q), cq2 = _mm256_set1_ps(v2.q);
        const __m256 cf0 = _mm256_set1_ps(static_cast<float>(v0.fog)), cf1 = _mm256_set1_ps(static_cast<float>(v1.fog)), cf2 = _mm256_set1_ps(static_cast<float>(v2.fog));
        const __m256i flatR = _mm256_set1_epi32(v2.r), flatG = _mm256_set1_epi32(v2.g), flatB = _mm256_set1_epi32(v2.b), flatA = _mm256_set1_epi32(v2.a);
        const __m256i fogRv = _mm256_set1_epi32(state.fogR), fogGv = _mm256_set1_epi32(state.fogG), fogBv = _mm256_set1_epi32(state.fogB);
        const __m256i vfix = _mm256_set1_epi32(static_cast<int>((alphaReg >> 32) & 0xFFu));
        const __m256i varef = _mm256_set1_epi32(aref);
        const __m256i vdatm = _mm256_set1_epi32(datm);
        const __m256i vfbmsk = _mm256_set1_epi32(static_cast<int>(fbmsk));
        const __m256i lo24 = _mm256_set1_epi32(0x00FFFFFF);
        const __m256i hi8 = _mm256_set1_epi32(static_cast<int>(0xFF000000u));
        const __m256 texWf = _mm256_set1_ps(static_cast<float>(texW));
        const __m256 texHf = _mm256_set1_ps(static_cast<float>(texH));
        const __m256 sixteen = _mm256_set1_ps(16.0f);
        const __m256 qMin = _mm256_set1_ps(1.0e-8f);
        const __m256 absMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
        const __m256i texRowConst = _mm256_set1_epi32(static_cast<int>((tbp & 31u) << 6));
        const __m256i tbpPage = _mm256_set1_epi32(static_cast<int>(tbp >> 5));
        const __m256i vtbw = _mm256_set1_epi32(static_cast<int>(tbw));
        const __m256i uMaskR = _mm256_set1_epi32(texW - 1), vMaskR = _mm256_set1_epi32(texH - 1);
        const __m256i vminU = _mm256_set1_epi32(minU), vmaxU = _mm256_set1_epi32(maxU);
        const __m256i vminV = _mm256_set1_epi32(minV), vmaxV = _mm256_set1_epi32(maxV);
        const __m256i ta0Hi = _mm256_set1_epi32(static_cast<int>(ta0 << 24));

        auto interp = [](__m256 c0, __m256 c1, __m256 c2, __m256 w0, __m256 w1, __m256 w2) [[msvc::forceinline]]
        {
            return _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(c0, w0), _mm256_mul_ps(c1, w1)), _mm256_mul_ps(c2, w2));
        };
        auto clamp255 = [&](__m256i v) [[msvc::forceinline]]
        {
            return _mm256_min_epi32(_mm256_max_epi32(v, izero), i255);
        };
        // (z0*w0 + z1*w1 + z2*w2 + 0.5) in double, then uint32 as the scalar cast (int64
        // truncation, low 32 bits) for |value| < 2^32.
        auto zHalf = [&](__m128 w0h, __m128 w1h, __m128 w2h) [[msvc::forceinline]]
        {
            __m256d d = _mm256_add_pd(_mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(z0, _mm256_cvtps_pd(w0h)), _mm256_mul_pd(z1, _mm256_cvtps_pd(w1h))),
                                                    _mm256_mul_pd(z2, _mm256_cvtps_pd(w2h))),
                                      halfD);
            d = _mm256_round_pd(d, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
            d = _mm256_add_pd(d, _mm256_and_pd(_mm256_cmp_pd(d, zeroD, _CMP_LT_OQ), two32));
            return _mm_xor_si128(_mm256_cvttpd_epi32(_mm256_sub_pd(d, two31)), _mm_set1_epi32(static_cast<int>(0x80000000u)));
        };
        auto wrapCoord8 = [&](__m256i c, uint32_t mode, __m256i sizeMask, __m256i rmin, __m256i rmax) [[msvc::forceinline]]
        {
            switch (mode)
            {
            case 0: // REPEAT
                return _mm256_and_si256(c, sizeMask);
            case 1: // CLAMP (clampInt(c, 0, size - 1))
                return _mm256_min_epi32(_mm256_max_epi32(c, izero), sizeMask);
            case 2: // REGION_CLAMP
                return _mm256_min_epi32(_mm256_max_epi32(c, rmin), rmax);
            default: // REGION_REPEAT
                return _mm256_or_si256(_mm256_and_si256(c, rmin), rmax);
            }
        };
        // Row and column parts of a texel's pixel index (row32(g_pageC32, tbp, tbw, v).pixel(u)).
        auto texRow = [&](__m256i v) [[msvc::forceinline]]
        {
            const __m256i page = _mm256_add_epi32(tbpPage, _mm256_mullo_epi32(_mm256_srli_epi32(v, 5), vtbw));
            return _mm256_add_epi32(_mm256_add_epi32(_mm256_slli_epi32(page, 11), texRowConst),
                                    _mm256_add_epi32(swz(lutCY, v), swz(lutBY, _mm256_srli_epi32(v, 3))));
        };
        auto texCol = [&](__m256i u) [[msvc::forceinline]]
        {
            return _mm256_add_epi32(_mm256_slli_epi32(_mm256_srli_epi32(u, 6), 11),
                                    _mm256_add_epi32(swz(lutCX, u), swz(lutBX, _mm256_srli_epi32(u, 3))));
        };
        // Sampler::point for 8 texels.
        auto fetch = [&](__m256i rowPart, __m256i colPart) [[msvc::forceinline]]
        {
            const __m256i addr = _mm256_and_si256(_mm256_slli_epi32(_mm256_add_epi32(rowPart, colPart), 2), memMask);
            const __m256i raw = _mm256_i32gather_epi32(reinterpret_cast<const int *>(vram), addr, 1);
            if constexpr (kTex == 3)
                return raw;
            else if constexpr (kTex == 4)
            {
                const __m256i rgb = _mm256_and_si256(raw, lo24);
                __m256i alpha = ta0Hi;
                if (aem)
                    alpha = _mm256_andnot_si256(_mm256_cmpeq_epi32(rgb, izero), alpha);
                return _mm256_or_si256(rgb, alpha);
            }
            else if constexpr (kTex == 5 || kTex == 6)
            {
                const __m256i idx = kTex == 5 ? _mm256_srli_epi32(raw, 28) : _mm256_and_si256(_mm256_srli_epi32(raw, 24), _mm256_set1_epi32(15));
                const __m256i lo = swz(pal16lo, idx);
                const __m256i hi = swz(pal16hi, idx);
                return _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(lo), _mm256_castsi256_ps(hi),
                                                            _mm256_castsi256_ps(_mm256_slli_epi32(idx, 28))));
            }
            else
            {
                const __m256i idx = _mm256_srli_epi32(raw, 24);
                if (palAll)
                    return _mm256_i32gather_epi32(reinterpret_cast<const int *>(pal), idx, 4);
                alignas(32) uint32_t ii[8];
                alignas(32) uint32_t oo[8];
                _mm256_store_si256(reinterpret_cast<__m256i *>(ii), idx);
                for (int i = 0; i < 8; ++i)
                    oo[i] = palette(static_cast<uint8_t>(ii[i]));
                return _mm256_load_si256(reinterpret_cast<const __m256i *>(oo));
            }
        };

        constexpr float kEdgeEpsilon = 1.0e-4f;
        for (int y = su.minY; y <= su.maxY; ++y)
        {
            if (!rowIsMine(y))
                continue;
            float py = static_cast<float>(y) + 0.5f;
            int rowMinX = su.minX;
            int rowMaxX = su.maxX;
            if (su.rasterSpan)
            {
                // drawTriangleFast's span narrowing, unchanged.
                constexpr double kSpanWeightMargin = 1.0e-2;
                constexpr int kSpanPixelMargin = 2;
                const double pxStart = static_cast<double>(su.minX) + 0.5;
                const double dpy = static_cast<double>(py) - static_cast<double>(su.fy2);
                const double w0s = (static_cast<double>(su.fy1 - su.fy2) * (pxStart - su.fx2) + static_cast<double>(su.fx2 - su.fx1) * dpy) * su.spanScale;
                const double w1s = (static_cast<double>(su.fy2 - su.fy0) * (pxStart - su.fx2) + static_cast<double>(su.fx0 - su.fx2) * dpy) * su.spanScale;
                const double w2s = 1.0 - w0s - w1s;
                const double ws[3] = {w0s, w1s, w2s};
                const double dws[3] = {su.dw0dx, su.dw1dx, su.dw2dx};
                double lo = static_cast<double>(su.minX);
                double hi = static_cast<double>(su.maxX);
                bool empty = false;
                for (int e = 0; e < 3 && !empty; ++e)
                {
                    const double limit = -static_cast<double>(kEdgeEpsilon) - kSpanWeightMargin;
                    if (dws[e] == 0.0)
                    {
                        if (ws[e] < limit)
                            empty = true;
                        continue;
                    }
                    const double xCross = static_cast<double>(su.minX) + (limit - ws[e]) / dws[e];
                    if (dws[e] > 0.0)
                        lo = std::max(lo, std::floor(xCross) - kSpanPixelMargin);
                    else
                        hi = std::min(hi, std::ceil(xCross) + kSpanPixelMargin);
                }
                if (empty || lo > hi)
                    continue;
                rowMinX = static_cast<int>(lo);
                rowMaxX = static_cast<int>(hi);
            }
            if (y < sy0 || y > sy1)
                continue; // PixelWriter::write drops the whole row

            const __m256 vb0 = _mm256_set1_ps((su.fx2 - su.fx1) * (py - su.fy2));
            const __m256 vb1 = _mm256_set1_ps((su.fx0 - su.fx2) * (py - su.fy2));
            const uint32_t yy = static_cast<uint32_t>(y);
            const uint32_t yc = static_cast<uint32_t>(kSwzCY[yy & 7u]);
            const uint32_t by = static_cast<uint32_t>(kSwzBY[(yy >> 3) & 3u]);
            const __m256i fbRow = _mm256_set1_epi32(static_cast<int>(((fbpBlock >> 5) + (yy >> 5) * fbw) * 2048u + (fbpBlock & 31u) * 64u + yc + by));
            const __m256i zRow = _mm256_set1_epi32(static_cast<int>(((zbpBlock >> 5) + (yy >> 5) * fbw) * 2048u + (zbpBlock & 31u) * 64u + yc + (by ^ 512u)));
            const int xBegin = std::max(rowMinX, sx0);
            const int xEnd = std::min(rowMaxX, sx1);
            const __m256i vxLimit = _mm256_set1_epi32(xEnd + 1);

            for (int x = xBegin; x <= xEnd; x += 8)
            {
                const __m256i xi = _mm256_add_epi32(_mm256_set1_epi32(x), iota);
                const __m256 px = _mm256_add_ps(_mm256_cvtepi32_ps(xi), half);
                const __m256 dx = _mm256_sub_ps(px, vfx2);
                const __m256 w0 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a0, dx), vb0), wind), inv);
                const __m256 w1 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a1, dx), vb1), wind), inv);
                const __m256 w2 = _mm256_sub_ps(_mm256_sub_ps(one, w0), w1);
                const __m256 cover = _mm256_and_ps(_mm256_and_ps(_mm256_cmp_ps(w0, eps, _CMP_NLT_UQ), _mm256_cmp_ps(w1, eps, _CMP_NLT_UQ)),
                                                   _mm256_cmp_ps(w2, eps, _CMP_NLT_UQ));
                __m256i live = _mm256_and_si256(_mm256_castps_si256(cover), _mm256_cmpgt_epi32(vxLimit, xi));
                if (_mm256_testz_si256(live, live))
                    continue;

                // Depth (the pixel lambda's early test).
                __m256i zv = izero, zAddr = izero, zOld = izero;
                if (zUsed)
                {
                    zv = _mm256_set_m128i(zHalf(_mm256_extractf128_ps(w0, 1), _mm256_extractf128_ps(w1, 1), _mm256_extractf128_ps(w2, 1)),
                                          zHalf(_mm256_castps256_ps128(w0), _mm256_castps256_ps128(w1), _mm256_castps256_ps128(w2)));
                    const __m256i xz = _mm256_add_epi32(_mm256_slli_epi32(_mm256_srli_epi32(xi, 6), 11),
                                                        _mm256_add_epi32(swz(lutCX, xi), swz(lutBXz, _mm256_srli_epi32(xi, 3))));
                    zAddr = _mm256_and_si256(_mm256_slli_epi32(_mm256_add_epi32(zRow, xz), 2), memMask);
                    if (depthRead || (depthWrite && kZ24))
                        zOld = _mm256_i32gather_epi32(reinterpret_cast<const int *>(vram), zAddr, 1);
                    if (depthRead)
                    {
                        const __m256i stored = kZ24 ? _mm256_and_si256(zOld, lo24) : zOld;
                        const __m256i zs = _mm256_xor_si256(zv, signBit);
                        const __m256i ss = _mm256_xor_si256(stored, signBit);
                        const __m256i pass = ztst == 3u ? _mm256_cmpgt_epi32(zs, ss) : _mm256_xor_si256(_mm256_cmpgt_epi32(ss, zs), allOnes);
                        live = _mm256_and_si256(live, pass);
                        if (_mm256_testz_si256(live, live))
                            continue;
                    }
                }

                __m256i r, g, b, a;
                if (iip)
                {
                    r = clamp255(_mm256_cvttps_epi32(interp(cr0, cr1, cr2, w0, w1, w2)));
                    g = clamp255(_mm256_cvttps_epi32(interp(cg0, cg1, cg2, w0, w1, w2)));
                    b = clamp255(_mm256_cvttps_epi32(interp(cb0, cb1, cb2, w0, w1, w2)));
                    a = clamp255(_mm256_cvttps_epi32(interp(ca0, ca1, ca2, w0, w1, w2)));
                }
                else
                {
                    r = flatR;
                    g = flatG;
                    b = flatB;
                    a = flatA;
                }

                if constexpr (kTex != 0)
                {
                    __m256 texU, texV;
                    if (fst)
                    {
                        const __m256i iu = _mm256_and_si256(_mm256_cvttps_epi32(interp(cu0, cu1, cu2, w0, w1, w2)), _mm256_set1_epi32(0xFFFF));
                        const __m256i iv = _mm256_and_si256(_mm256_cvttps_epi32(interp(cv0, cv1, cv2, w0, w1, w2)), _mm256_set1_epi32(0xFFFF));
                        texU = _mm256_div_ps(_mm256_cvtepi32_ps(iu), sixteen);
                        texV = _mm256_div_ps(_mm256_cvtepi32_ps(iv), sixteen);
                    }
                    else
                    {
                        const __m256 is = interp(cs0, cs1, cs2, w0, w1, w2);
                        const __m256 it = interp(ct0, ct1, ct2, w0, w1, w2);
                        const __m256 iq = interp(cq0, cq1, cq2, w0, w1, w2);
                        const __m256 q = _mm256_blendv_ps(one, iq, _mm256_cmp_ps(_mm256_and_ps(iq, absMask), qMin, _CMP_GT_OQ));
                        const __m256 invQ = _mm256_div_ps(one, q);
                        texU = _mm256_mul_ps(_mm256_mul_ps(is, invQ), texWf);
                        texV = _mm256_mul_ps(_mm256_mul_ps(it, invQ), texHf);
                    }

                    __m256i texel;
                    if (!linear)
                    {
                        const __m256i tu = wrapCoord8(_mm256_cvttps_epi32(texU), wrapU, uMaskR, vminU, vmaxU);
                        const __m256i tv = wrapCoord8(_mm256_cvttps_epi32(texV), wrapV, vMaskR, vminV, vmaxV);
                        texel = fetch(texRow(tv), texCol(tu));
                    }
                    else
                    {
                        const __m256 sU = _mm256_sub_ps(texU, half);
                        const __m256 sV = _mm256_sub_ps(texV, half);
                        const __m256i iu0 = _mm256_cvttps_epi32(_mm256_floor_ps(sU));
                        const __m256i iv0 = _mm256_cvttps_epi32(_mm256_floor_ps(sV));
                        const __m256 fx = _mm256_sub_ps(sU, _mm256_cvtepi32_ps(iu0));
                        const __m256 fy = _mm256_sub_ps(sV, _mm256_cvtepi32_ps(iv0));
                        const __m256i col0 = texCol(wrapCoord8(iu0, wrapU, uMaskR, vminU, vmaxU));
                        const __m256i col1 = texCol(wrapCoord8(_mm256_add_epi32(iu0, ione), wrapU, uMaskR, vminU, vmaxU));
                        const __m256i row0 = texRow(wrapCoord8(iv0, wrapV, vMaskR, vminV, vmaxV));
                        const __m256i row1 = texRow(wrapCoord8(_mm256_add_epi32(iv0, ione), wrapV, vMaskR, vminV, vmaxV));
                        const __m256i c00 = fetch(row0, col0);
                        const __m256i c10 = fetch(row0, col1);
                        const __m256i c01 = fetch(row1, col0);
                        const __m256i c11 = fetch(row1, col1);
                        texel = _mm256_or_si256(_mm256_or_si256(bilinearChannel<0>(c00, c10, c01, c11, fx, fy),
                                                                _mm256_slli_epi32(bilinearChannel<8>(c00, c10, c01, c11, fx, fy), 8)),
                                                _mm256_or_si256(_mm256_slli_epi32(bilinearChannel<16>(c00, c10, c01, c11, fx, fy), 16),
                                                                _mm256_slli_epi32(bilinearChannel<24>(c00, c10, c01, c11, fx, fy), 24)));
                    }

                    // combine()
                    const __m256i tr = _mm256_and_si256(texel, i255);
                    const __m256i tg = _mm256_and_si256(_mm256_srli_epi32(texel, 8), i255);
                    const __m256i tb = _mm256_and_si256(_mm256_srli_epi32(texel, 16), i255);
                    const __m256i ta = _mm256_srli_epi32(texel, 24);
                    switch (tfx)
                    {
                    case 0: // MODULATE
                        r = _mm256_min_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tr, r), 7), i255);
                        g = _mm256_min_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tg, g), 7), i255);
                        b = _mm256_min_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tb, b), 7), i255);
                        if (tcc)
                            a = _mm256_min_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(ta, a), 7), i255);
                        break;
                    case 2: // HIGHLIGHT
                    case 3: // HIGHLIGHT2
                        r = _mm256_min_epi32(_mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tr, r), 7), a), i255);
                        g = _mm256_min_epi32(_mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tg, g), 7), a), i255);
                        b = _mm256_min_epi32(_mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(tb, b), 7), a), i255);
                        if (tcc)
                            a = tfx == 2u ? _mm256_min_epi32(_mm256_add_epi32(ta, a), i255) : ta;
                        break;
                    default: // DECAL
                        r = tr;
                        g = tg;
                        b = tb;
                        if (tcc)
                            a = ta;
                        break;
                    }
                }

                // PixelWriter::write
                if (fge)
                {
                    const __m256i fog = clamp255(_mm256_cvttps_epi32(interp(cf0, cf1, cf2, w0, w1, w2)));
                    const __m256i inverseFog = _mm256_sub_epi32(i255, fog);
                    r = _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(fog, r), 8), _mm256_srli_epi32(_mm256_mullo_epi32(inverseFog, fogRv), 8));
                    g = _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(fog, g), 8), _mm256_srli_epi32(_mm256_mullo_epi32(inverseFog, fogGv), 8));
                    b = _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(fog, b), 8), _mm256_srli_epi32(_mm256_mullo_epi32(inverseFog, fogBv), 8));
                }

                __m256i fbLive = live, zLive = live, keepAlpha = izero;
                if (ate)
                {
                    __m256i pass;
                    switch (atst)
                    {
                    case 0: pass = izero; break;
                    case 1: pass = allOnes; break;
                    case 2: pass = _mm256_cmpgt_epi32(varef, a); break;                              // a < aref
                    case 3: pass = _mm256_xor_si256(_mm256_cmpgt_epi32(a, varef), allOnes); break;   // a <= aref
                    case 4: pass = _mm256_cmpeq_epi32(a, varef); break;
                    case 5: pass = _mm256_xor_si256(_mm256_cmpgt_epi32(varef, a), allOnes); break;   // a >= aref
                    case 6: pass = _mm256_cmpgt_epi32(a, varef); break;                              // a > aref
                    default: pass = _mm256_xor_si256(_mm256_cmpeq_epi32(a, varef), allOnes); break; // a != aref
                    }
                    // alphaWriteMask: what a failing pixel still writes (TEST.AFAIL).
                    const __m256i passed = _mm256_and_si256(live, pass);
                    switch (afail)
                    {
                    case 0: // KEEP
                        fbLive = passed;
                        zLive = passed;
                        break;
                    case 1: // FB_ONLY
                        zLive = passed;
                        break;
                    case 2: // ZB_ONLY
                        fbLive = passed;
                        break;
                    default: // RGB_ONLY (FB_ONLY unless the frame is CT32)
                        zLive = passed;
                        if constexpr (!kFb24)
                            keepAlpha = _mm256_andnot_si256(pass, live);
                        break;
                    }
                    if (_mm256_testz_si256(_mm256_or_si256(fbLive, zLive), _mm256_or_si256(fbLive, zLive)))
                        continue;
                }

                const __m256i xc = _mm256_add_epi32(_mm256_slli_epi32(_mm256_srli_epi32(xi, 6), 11),
                                                    _mm256_add_epi32(swz(lutCX, xi), swz(lutBX, _mm256_srli_epi32(xi, 3))));
                const __m256i fbAddr = _mm256_and_si256(_mm256_slli_epi32(_mm256_add_epi32(fbRow, xc), 2), memMask);
                const __m256i fbRaw = _mm256_i32gather_epi32(reinterpret_cast<const int *>(vram), fbAddr, 1);
                const __m256i fbrgba = kFb24 ? _mm256_or_si256(_mm256_and_si256(fbRaw, lo24), signBit) : fbRaw;
                if (dateOn)
                {
                    const __m256i dateOk = _mm256_cmpeq_epi32(_mm256_srli_epi32(fbRaw, 31), vdatm);
                    fbLive = _mm256_and_si256(fbLive, dateOk);
                    zLive = _mm256_and_si256(zLive, dateOk);
                    keepAlpha = _mm256_and_si256(keepAlpha, dateOk);
                    if (_mm256_testz_si256(_mm256_or_si256(fbLive, zLive), _mm256_or_si256(fbLive, zLive)))
                        continue;
                }

                if (abe)
                {
                    const __m256i dr = _mm256_and_si256(fbrgba, i255);
                    const __m256i dg = _mm256_and_si256(_mm256_srli_epi32(fbrgba, 8), i255);
                    const __m256i db = _mm256_and_si256(_mm256_srli_epi32(fbrgba, 16), i255);
                    const __m256i da = _mm256_srli_epi32(fbrgba, 24);
                    const __m256i cAlpha = csel == 0u ? a : csel == 1u ? da : vfix;
                    auto pick = [&](uint32_t sel, __m256i cs, __m256i cd) [[msvc::forceinline]]
                    {
                        return sel == 0u ? cs : sel == 1u ? cd : izero;
                    };
                    auto blendChannel = [&](__m256i cs, __m256i cd) [[msvc::forceinline]]
                    {
                        const __m256i diff = _mm256_sub_epi32(pick(asel, cs, cd), pick(bsel, cs, cd));
                        return clamp255(_mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(diff, cAlpha), 7), pick(dsel, cs, cd)));
                    };
                    __m256i nr = blendChannel(r, dr);
                    __m256i ng = blendChannel(g, dg);
                    __m256i nb = blendChannel(b, db);
                    if (pabe)
                    {
                        const __m256i on = _mm256_cmpgt_epi32(_mm256_and_si256(a, _mm256_set1_epi32(0x80)), izero);
                        nr = _mm256_blendv_epi8(r, nr, on);
                        ng = _mm256_blendv_epi8(g, ng, on);
                        nb = _mm256_blendv_epi8(b, nb, on);
                    }
                    r = nr;
                    g = ng;
                    b = nb;
                }
                if (fbaOr)
                    a = _mm256_or_si256(a, _mm256_set1_epi32(0x80));

                __m256i out = _mm256_or_si256(_mm256_or_si256(r, _mm256_slli_epi32(g, 8)), _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_slli_epi32(a, 24)));
                if (fbmsk != 0u)
                    out = _mm256_or_si256(_mm256_andnot_si256(vfbmsk, out), _mm256_and_si256(fbrgba, vfbmsk));
                if constexpr (!kFb24)
                {
                    // RGB_ONLY failures keep the destination alpha (preserveDestinationAlpha).
                    if (ate && afail == 3u)
                        out = _mm256_blendv_epi8(out, _mm256_or_si256(_mm256_and_si256(out, lo24), _mm256_and_si256(fbrgba, hi8)), keepAlpha);
                }
                if constexpr (kFb24)
                    out = _mm256_or_si256(_mm256_and_si256(fbRaw, hi8), _mm256_and_si256(out, lo24));

                alignas(32) uint32_t fa[8];
                alignas(32) uint32_t fo[8];
                alignas(32) uint32_t za[8];
                alignas(32) uint32_t zo[8];
                _mm256_store_si256(reinterpret_cast<__m256i *>(fa), fbAddr);
                _mm256_store_si256(reinterpret_cast<__m256i *>(fo), out);
                if (depthWrite)
                {
                    const __m256i zOut = kZ24 ? _mm256_or_si256(_mm256_and_si256(zOld, hi8), _mm256_and_si256(zv, lo24)) : zv;
                    _mm256_store_si256(reinterpret_cast<__m256i *>(za), zAddr);
                    _mm256_store_si256(reinterpret_cast<__m256i *>(zo), zOut);
                }
                const uint32_t mf = static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(fbLive)));
                const uint32_t mz = depthWrite ? static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(zLive))) : 0u;
                uint32_t m = mf | mz;
                while (m != 0u)
                {
                    const uint32_t i = _tzcnt_u32(m);
                    const uint32_t bit = 1u << i;
                    m &= m - 1u;
                    if (mf & bit)
                        store32(vram + fa[i], fo[i]);
                    if (mz & bit)
                        store32(vram + za[i], zo[i]);
                }
            }
        }
        return true;
    }
}
// ---- end claude-titlesimd ----------------------------------------------------------------------

namespace fastras
{
    // The triangle fast path (see GSCpuBackend::DrawTriangle): the generic
    // path's setup, edge test and per-pixel arithmetic, with WritePixel and
    // SampleTexture replaced by PixelWriter and Sampler. A separate function so
    // the generic path's code is compiled exactly as before.
    template <class Palette, class GenericSample>
    __declspec(noinline) void drawTriangleFast(const GSPrimitiveBatch &batch, uint8_t *vram, GSMem::TexturePageCache *serialCache,
                                               Palette &palette, GenericSample &genericSample, bool earlyDepth)
    {
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const auto &ctx = state.context;
    const auto &tex = ctx.tex0;
    const bool depthTestEnabled = (ctx.test & (1ull << 16)) != 0u;
    const uint32_t ztestMethod = depthTestEnabled ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
    if (earlyDepth && ztestMethod == 0u)
        return;
    const u32 zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    const u32 fbw = std::max<u32>(ctx.frame.fbw, 1u);

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    float fx0 = v0.x - static_cast<float>(ofx);
    float fy0 = v0.y - static_cast<float>(ofy);
    float fx1 = v1.x - static_cast<float>(ofx);
    float fy1 = v1.y - static_cast<float>(ofy);
    float fx2 = v2.x - static_cast<float>(ofx);
    float fy2 = v2.y - static_cast<float>(ofy);

    int minX = static_cast<int>(std::floor(std::min({fx0, fx1, fx2})));
    int maxX = static_cast<int>(std::ceil(std::max({fx0, fx1, fx2})));
    int minY = static_cast<int>(std::floor(std::min({fy0, fy1, fy2})));
    int maxY = static_cast<int>(std::ceil(std::max({fy0, fy1, fy2})));

    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);
    maxX = clampInt(maxX, ctx.scissor.x0, ctx.scissor.x1);
    minY = clampInt(minY, ctx.scissor.y0, ctx.scissor.y1);
    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Speed: per row, narrow [minX, maxX] to the pixels whose barycentric
    // weights can pass the edge test. The weights are linear in x, so the span is
    // solved in double precision and then widened by a safety margin (in weight
    // space and in pixels); every pixel inside it still goes through the exact
    // per-pixel test below, so coverage is unchanged. Skips the empty corners of
    // the bounding box, which dominate for thin or diagonal triangles.
    // PS2X_RASTER_SPAN=0 disables it.
    static const bool s_rasterSpan = []
    {
        const char *v = std::getenv("PS2X_RASTER_SPAN");
        return !(v && v[0] == '0');
    }();
    const double spanScale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
    const double dw0dx = static_cast<double>(fy1 - fy2) * spanScale;
    const double dw1dx = static_cast<double>(fy2 - fy0) * spanScale;
    const double dw2dx = -dw0dx - dw1dx;

    // Walks the covered pixels: beginRow(y) once per drawn row, then
    // pixel(x, y, w0, w1, w2) for every pixel passing the edge test.
    auto rasterize = [&](auto &&beginRow, auto &&pixel)
    {
        for (int y = minY; y <= maxY; ++y)
        {
            if (!rowIsMine(y))
                continue;
            float py = static_cast<float>(y) + 0.5f;
            int rowMinX = minX;
            int rowMaxX = maxX;
            if (s_rasterSpan)
            {
                constexpr double kSpanWeightMargin = 1.0e-2;
                constexpr int kSpanPixelMargin = 2;
                const double pxStart = static_cast<double>(minX) + 0.5;
                const double dpy = static_cast<double>(py) - static_cast<double>(fy2);
                const double w0s = (static_cast<double>(fy1 - fy2) * (pxStart - fx2) + static_cast<double>(fx2 - fx1) * dpy) * spanScale;
                const double w1s = (static_cast<double>(fy2 - fy0) * (pxStart - fx2) + static_cast<double>(fx0 - fx2) * dpy) * spanScale;
                const double w2s = 1.0 - w0s - w1s;
                const double ws[3] = {w0s, w1s, w2s};
                const double dws[3] = {dw0dx, dw1dx, dw2dx};
                double lo = static_cast<double>(minX);
                double hi = static_cast<double>(maxX);
                bool empty = false;
                for (int e = 0; e < 3 && !empty; ++e)
                {
                    const double limit = -static_cast<double>(kEdgeEpsilon) - kSpanWeightMargin;
                    if (dws[e] == 0.0)
                    {
                        if (ws[e] < limit)
                            empty = true;
                        continue;
                    }
                    // w(x) = ws + dws * (x - minX) >= limit
                    const double xCross = static_cast<double>(minX) + (limit - ws[e]) / dws[e];
                    if (dws[e] > 0.0)
                        lo = std::max(lo, std::floor(xCross) - kSpanPixelMargin);
                    else
                        hi = std::min(hi, std::ceil(xCross) + kSpanPixelMargin);
                }
                if (empty || lo > hi)
                    continue;
                rowMinX = static_cast<int>(lo);
                rowMaxX = static_cast<int>(hi);
            }
            beginRow(y);
            for (int x = rowMinX; x <= rowMaxX; ++x)
            {
                float px = static_cast<float>(x) + 0.5f;

                float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
                float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
                float w2 = 1.0f - w0 - w1;

                if (w0 < -kEdgeEpsilon || w1 < -kEdgeEpsilon || w2 < -kEdgeEpsilon)
                    continue;

                pixel(x, y, w0, w1, w2);
            }
        }
    };

    dispatch(ctx.frame.psm, ctx.zbuf.psm, textureKind(state), [&](auto fb24Tag, auto z24Tag, auto texTag) 
    {
        constexpr bool kFb24 = decltype(fb24Tag)::value;
        constexpr bool kZ24 = decltype(z24Tag)::value;
        constexpr int kTex = decltype(texTag)::value;
        if (simdTri())
        {
            if constexpr (kTex == 1)
                simdCount(kSimdGeneric);
            else if (serialCache != nullptr)
                simdCount(kSimdSerial);
            else
            {
                const TriSetup su{minX, maxX, minY, maxY, fx0, fy0, fx1, fy1, fx2, fy2, winding, invAbsDenom, std::fabs(denom),
                                  spanScale, dw0dx, dw1dx, dw2dx, s_rasterSpan, ztestMethod};
                if (drawTriangleSimd<kFb24, kZ24, kTex>(su, state, v0, v1, v2, vram, palette))
                    return;
            }
        }
        PixelWriter<kFb24, kZ24> writer;
        writer.init(state, vram);
        const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);
        const bool depthRead = ztestMethod >= 2u;
        const bool iip = state.prim.iip;
        const bool fst = state.prim.fst;

        auto beginRow = [&](int y) [[msvc::forceinline]] { writer.beginRow(y); };
        auto pixel = [&](int x, int y, float w0, float w1, float w2) [[msvc::forceinline]]
        {
            (void)y;
            const uint32_t z = static_cast<uint32_t>(v0.z * w0 + v1.z * w1 + v2.z * w2 + 0.5);
            const uint32_t zAddr = writer.zAddr(x);
            if (depthRead && !writer.depthPasses(z, zAddr))
                return;

            uint8_t r, g, b, a;
            if (iip)
            {
                r = clampU8(static_cast<int>(v0.r * w0 + v1.r * w1 + v2.r * w2));
                g = clampU8(static_cast<int>(v0.g * w0 + v1.g * w1 + v2.g * w2));
                b = clampU8(static_cast<int>(v0.b * w0 + v1.b * w1 + v2.b * w2));
                a = clampU8(static_cast<int>(v0.a * w0 + v1.a * w1 + v2.a * w2));
            }
            else
            {
                r = v2.r;
                g = v2.g;
                b = v2.b;
                a = v2.a;
            }

            if constexpr (kTex != 0)
            {
                float is, it, iq;
                uint16_t iu, iv;
                if (fst)
                {
                    iu = static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2);
                    iv = static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2);
                    is = 0.0f;
                    it = 0.0f;
                    iq = 1.0f;
                }
                else
                {
                    is = v0.s * w0 + v1.s * w1 + v2.s * w2;
                    it = v0.t * w0 + v1.t * w1 + v2.t * w2;
                    iq = v0.q * w0 + v1.q * w1 + v2.q * w2;
                    iu = 0;
                    iv = 0;
                }

                uint32_t texel;
                if constexpr (kTex == 1)
                    texel = genericSample(is, it, iq, iu, iv);
                else
                    texel = sampler.sample(is, it, iq, iu, iv);

                const uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                const uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                const uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                const uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);
                const TextureCombineResult color = combine(tex, r, g, b, a, tr, tg, tb, ta);
                r = color.r;
                g = color.g;
                b = color.b;
                a = color.a;
            }

            const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
            writer.write(x, zAddr, z, r, g, b, a, fog, true);
        };
        rasterize(beginRow, pixel);
    });
    }
}

namespace fastras
{
    // The sprite fast path (see GSCpuBackend::DrawSprite), same structure as
    // drawTriangleFast: the generic setup and per-pixel arithmetic with
    // PixelWriter/Sampler in place of WritePixel/SampleTexture.
    // lastSampleOnly: only sample the last pixel's texels (through serialCache),
    // writing nothing; used to leave the serial texture cache as the serial
    // draw would (see drawOwnTargetSpriteParallel).
    template <class Palette, class GenericSample>
    __declspec(noinline) void drawSpriteFast(const GSPrimitiveBatch &batch, uint8_t *vram, GSMem::TexturePageCache *serialCache,
                                             Palette &palette, GenericSample &genericSample, bool lastSampleOnly = false)
    {
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;
    u32 z1 = static_cast<u32>(v1.z);

    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);

    const int unclippedX0 = x0;
    const int unclippedY0 = y0;
    const int spanX = std::max(1, x1 - x0);
    const int spanY = std::max(1, y1 - y0);
    const int unclippedX1 = unclippedX0 + spanX - 1;
    const int unclippedY1 = unclippedY0 + spanY - 1;

    // If the sprite rectangle is fully outside scissor, nothing should render.
    if (unclippedX1 < ctx.scissor.x0 || unclippedX0 > ctx.scissor.x1 ||
        unclippedY1 < ctx.scissor.y0 || unclippedY0 > ctx.scissor.y1)
        return;

    const int drawX0 = clampInt(unclippedX0, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY0 = clampInt(unclippedY0, ctx.scissor.y0, ctx.scissor.y1);
    const int drawX1 = clampInt(unclippedX1, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY1 = clampInt(unclippedY1, ctx.scissor.y0, ctx.scissor.y1);

    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;
    const auto &tex = ctx.tex0;
    dispatch(ctx.frame.psm, ctx.zbuf.psm, textureKind(state), [&](auto fb24Tag, auto z24Tag, auto texTag) 
    {
        constexpr bool kFb24 = decltype(fb24Tag)::value;
        constexpr bool kZ24 = decltype(z24Tag)::value;
        constexpr int kTex = decltype(texTag)::value;
        PixelWriter<kFb24, kZ24> writer;
        writer.init(state, vram);

        if constexpr (kTex == 0)
        {
            for (int y = drawY0; y <= drawY1; ++y)
            {
                if (!rowIsMine(y))
                    continue;
                writer.beginRow(y);
                for (int x = drawX0; x <= drawX1; ++x)
                    writer.write(x, writer.zAddr(x), z1, r, g, b, a, v1.fog, false);
            }
        }
        else
        {
            const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);
            const int texW = state.textureWidth;
            const int texH = state.textureHeight;

            float u0f, v0f, u1f, v1f;
            if (state.prim.fst)
            {
                u0f = static_cast<float>(v0.u >> 4);
                v0f = static_cast<float>(v0.v >> 4);
                u1f = static_cast<float>(v1.u >> 4);
                v1f = static_cast<float>(v1.v >> 4);
            }
            else
            {
                const float q0 = fabsQ(v0.q);
                const float q1 = fabsQ(v1.q);
                u0f = (v0.s / q0) * static_cast<float>(texW);
                v0f = (v0.t / q0) * static_cast<float>(texH);
                u1f = (v1.s / q1) * static_cast<float>(texW);
                v1f = (v1.t / q1) * static_cast<float>(texH);
            }

            float spriteW = static_cast<float>(spanX);
            float spriteH = static_cast<float>(spanY);
            if (spriteW < 1.0f)
                spriteW = 1.0f;
            if (spriteH < 1.0f)
                spriteH = 1.0f;

            const int firstY = lastSampleOnly ? drawY1 : drawY0;
            const int firstX = lastSampleOnly ? drawX1 : drawX0;
            for (int y = firstY; y <= drawY1; ++y)
            {
                if (!rowIsMine(y))
                    continue;
                writer.beginRow(y);
                float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;
                float texVf = v0f + (v1f - v0f) * ty;

                for (int x = (y == drawY1 ? firstX : drawX0); x <= drawX1; ++x)
                {
                    float tx = (static_cast<float>(x - unclippedX0) + 0.5f) / spriteW;
                    float texUf = u0f + (u1f - u0f) * tx;
                    uint32_t texel = 0xFFFF00FFu;
                    if (state.prim.fst)
                    {
                        const int fixedU = static_cast<int>((texUf * 16.0f) + 0.5f);
                        const int fixedV = static_cast<int>((texVf * 16.0f) + 0.5f);
                        const uint16_t sampleU = static_cast<uint16_t>(clampInt(fixedU, 0, 0xFFFF));
                        const uint16_t sampleV = static_cast<uint16_t>(clampInt(fixedV, 0, 0xFFFF));
                        if constexpr (kTex == 1)
                            texel = genericSample(0.0f, 0.0f, 1.0f, sampleU, sampleV);
                        else
                            texel = sampler.sample(0.0f, 0.0f, 1.0f, sampleU, sampleV);
                    }
                    else
                    {
                        if constexpr (kTex == 1)
                            texel = genericSample(texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);
                        else
                            texel = sampler.sample(texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);
                    }

                    uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                    uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                    uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                    uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                    if (lastSampleOnly)
                        continue;
                    const TextureCombineResult color = combine(tex, r, g, b, a, tr, tg, tb, ta);
                    writer.write(x, writer.zAddr(x), z1, color.r, color.g, color.b, color.a, v1.fog, false);
                }
            }
        }
    });
    }

    // ---- Serial sprites split across threads -------------------------------
    // Sprites the frontend keeps serial (they sample the buffer they draw into)
    // are drawn by a small pool when the texels they can read lie in pages that
    // the draw does not write (frame and Z pages disjoint from the texture's):
    // then every pixel reads the same texels in any order, and each pixel has
    // one owner thread, so VRAM ends up the same. The serial texture page cache
    // is left as the serial draw leaves it: the draw starts only if the cached
    // page (if any) still matches VRAM, and afterwards the last pixel's texels
    // are looked up through it again (same lookups, same last page).
    // PS2X_GS_OWNPAR=0 turns it off; =N sets the thread count (default: as many
    // as the frontend's PS2X_GS_WORKERS).
    struct OwnPool
    {
        uint32_t n = 1;
        std::mutex busy;
        std::atomic<uint64_t> generation{0};
        std::atomic<uint32_t> remaining{0};
        const GSPrimitiveBatch *batch = nullptr;
        uint8_t *vram = nullptr;
        uint32_t minPixels = 2048;
    };

    inline void ownPoolDraw(OwnPool &pool, uint32_t k)
    {
        t_rowIndex = k;
        t_rowCount = pool.n;
        auto noPalette = [](uint8_t) -> uint32_t { return 0u; };
        auto noGeneric = [](float, float, float, uint16_t, uint16_t) -> uint32_t { return 0u; };
        drawSpriteFast(*pool.batch, pool.vram, nullptr, noPalette, noGeneric);
        t_rowIndex = 0u;
        t_rowCount = 1u;
    }

    inline OwnPool *ownPool()
    {
        static OwnPool *const pool = []() -> OwnPool *
        {
            uint32_t n;
            const char *v = std::getenv("PS2X_GS_OWNPAR");
            if (v && *v)
                n = static_cast<uint32_t>(std::clamp<unsigned long>(std::strtoul(v, nullptr, 0), 0ul, 16ul));
            else if (const char *w = std::getenv("PS2X_GS_WORKERS"); w && *w)
                n = static_cast<uint32_t>(std::clamp<unsigned long>(std::strtoul(w, nullptr, 0), 1ul, 16ul));
            else
                n = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::thread::hardware_concurrency()) - 2, 1, 4));
            std::fprintf(stderr, "[gs] serial sprite threads: %u\n", n <= 1u ? 1u : n);
            if (n <= 1u || !enabled())
                return nullptr;
            OwnPool *p = new OwnPool; // never freed: detached threads use it
            p->n = n;
            if (const char *m = std::getenv("PS2X_GS_OWNPAR_MIN"); m && *m)
                p->minPixels = static_cast<uint32_t>(std::strtoul(m, nullptr, 0));
            for (uint32_t k = 1; k < n; ++k)
            {
                std::thread([p, k]
                {
                    uint64_t seen = 0;
                    for (;;)
                    {
                        uint64_t gen = p->generation.load(std::memory_order_acquire);
                        for (int spin = 0; gen == seen && spin < 2048; ++spin)
                        {
                            _mm_pause();
                            gen = p->generation.load(std::memory_order_acquire);
                        }
                        while (gen == seen)
                        {
                            p->generation.wait(seen, std::memory_order_acquire);
                            gen = p->generation.load(std::memory_order_acquire);
                        }
                        seen = gen;
                        ownPoolDraw(*p, k);
                        if (p->remaining.fetch_sub(1u, std::memory_order_acq_rel) == 1u)
                            p->remaining.notify_one();
                    }
                }).detach();
            }
            return p;
        }();
        return pool;
    }

    // Pages [lo, hi] (8 KB units) that a 32-bit-layout buffer region can touch.
    struct PageSpan
    {
        uint32_t lo, hi;
        bool overlaps(const PageSpan &o) const { return lo <= o.hi && o.lo <= hi; }
    };
    inline PageSpan pageSpan(uint32_t block, uint32_t bw, int r0, int r1, int c0, int c1)
    {
        return {block / 32u + static_cast<uint32_t>(r0 / 32) * bw + static_cast<uint32_t>(c0 / 64),
                block / 32u + static_cast<uint32_t>(r1 / 32) * bw + static_cast<uint32_t>(c1 / 64)};
    }

    // Range of texel coordinates wrapTextureCoordinate can return.
    inline bool texelRange(uint8_t mode, int size, uint16_t regionMin, uint16_t regionMax, int &lo, int &hi)
    {
        switch (mode & 3u)
        {
        case 0: // REPEAT: c & (size - 1)
        case 1: // CLAMP
            lo = 0;
            hi = size - 1;
            return size > 0;
        case 2: // REGION_CLAMP: min(max(c, rmin), rmax)
            lo = std::min<int>(regionMin, regionMax);
            hi = regionMax;
            return true;
        default:
            return false;
        }
    }

    // Layout of GSMem::TexturePageCache (private members), to check its page.
    struct TexturePageCacheView
    {
        alignas(64) std::array<uint8_t, GSMem::TexturePageCache::kPageSize> bytes;
        uint32_t pageBase;
    };
    static_assert(sizeof(TexturePageCacheView) == sizeof(GSMem::TexturePageCache));

    // Returns false (nothing drawn) when the sprite must be drawn serially.
    inline bool drawSerialSpriteParallel(const GSPrimitiveBatch &batch, uint8_t *vram, GSMem::TexturePageCache &serialCache)
    {
        const GSDrawState &state = batch.state;
        if (textureKind(state) != 3)
            return false;
        OwnPool *const pool = ownPool();
        if (!pool)
            return false;
        const auto &ctx = state.context;
        const GSVertex &v0 = batch.vertices[0];
        const GSVertex &v1 = batch.vertices[1];
        const int ofx = ctx.xyoffset.ofx >> 4;
        const int ofy = ctx.xyoffset.ofy >> 4;
        int x0 = static_cast<int>(v0.x) - ofx, y0 = static_cast<int>(v0.y) - ofy;
        int x1 = static_cast<int>(v1.x) - ofx, y1 = static_cast<int>(v1.y) - ofy;
        if (x0 > x1)
            std::swap(x0, x1);
        if (y0 > y1)
            std::swap(y0, y1);
        const int ux1 = x0 + std::max(1, x1 - x0) - 1;
        const int uy1 = y0 + std::max(1, y1 - y0) - 1;
        if (ux1 < ctx.scissor.x0 || x0 > ctx.scissor.x1 || uy1 < ctx.scissor.y0 || y0 > ctx.scissor.y1)
            return false;
        const int dx0 = clampInt(x0, ctx.scissor.x0, ctx.scissor.x1);
        const int dy0 = clampInt(y0, ctx.scissor.y0, ctx.scissor.y1);
        const int dx1 = clampInt(ux1, ctx.scissor.x0, ctx.scissor.x1);
        const int dy1 = clampInt(uy1, ctx.scissor.y0, ctx.scissor.y1);
        if (dx0 > dx1 || dy0 > dy1 || dx0 < 0 || dy0 < 0)
            return false;
        if (static_cast<uint64_t>(dx1 - dx0 + 1) * static_cast<uint64_t>(dy1 - dy0 + 1) < pool->minPixels)
            return false;

        // Texels the sampler can read.
        const uint64_t clamp = ctx.clamp;
        int tu0, tu1, tv0, tv1;
        if (!texelRange(static_cast<uint8_t>(clamp & 3u), state.textureWidth,
                        static_cast<uint16_t>((clamp >> 4) & 0x3FFu), static_cast<uint16_t>((clamp >> 14) & 0x3FFu), tu0, tu1) ||
            !texelRange(static_cast<uint8_t>((clamp >> 2) & 3u), state.textureHeight,
                        static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), tv0, tv1))
            return false;
        const uint32_t tbp = ctx.tex0.tbp0;
        if ((tbp % 32u) != 0u)
            return false;
        const PageSpan texPages = pageSpan(tbp, ctx.tex0.tbw, tv0, tv1, tu0, tu1);
        const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
        const PageSpan fbPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, dy0, dy1, dx0, dx1);
        constexpr uint32_t kPages = static_cast<uint32_t>(GSMem::MEMORY_SIZE / GSMem::TexturePageCache::kPageSize);
        if (texPages.hi >= kPages || fbPages.hi >= kPages)
            return false;

        // In place (texture pages are frame pages): allowed when the texture is
        // the frame buffer itself and every pixel's sample depends only on its
        // own texel (fst coordinates landing on texel centres or, point
        // sampled, on its own texel; the other bilinear taps then have weight
        // 0). Each pixel reads its texel before writing it and no other pixel
        // writes it, so the serial draw, through its page cache or not, reads
        // only pre-draw values, as the threads do.
        const bool inPlace = texPages.overlaps(fbPages);
        thread_local std::vector<int16_t> colTex, rowTex;
        const bool linear = state.linearFilter;
        if (inPlace)
        {
            if (!state.prim.fst ||
                tbp != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != fbw)
                return false;
            const int spanX = std::max(1, x1 - x0);
            const int spanY = std::max(1, y1 - y0);
            const float spriteW = static_cast<float>(spanX);
            const float spriteH = static_cast<float>(spanY);
            // Texel columns/rows each pixel column/row samples (pairs: tap 0, tap 1).
            auto axis = [&](int p, int unclipped0, float span, float a0, float a1, int size, uint8_t mode,
                            uint16_t rmin, uint16_t rmax, int16_t *out) -> bool
            {
                const float t = (static_cast<float>(p - unclipped0) + 0.5f) / span;
                const float tf = a0 + (a1 - a0) * t;
                const int fixed = static_cast<int>((tf * 16.0f) + 0.5f);
                const uint16_t s16 = static_cast<uint16_t>(clampInt(fixed, 0, 0xFFFF));
                const float texF = static_cast<float>(s16) / 16.0f;
                if (!linear)
                {
                    const int c = wrapTextureCoordinate(static_cast<int>(texF), size, mode, rmin, rmax);
                    out[0] = out[1] = static_cast<int16_t>(c);
                    return c == p;
                }
                const float sm = texF - 0.5f;
                const int i0 = static_cast<int>(std::floor(sm));
                const float f = sm - static_cast<float>(i0);
                const int c0 = wrapTextureCoordinate(i0, size, mode, rmin, rmax);
                const int c1 = wrapTextureCoordinate(i0 + 1, size, mode, rmin, rmax);
                out[0] = static_cast<int16_t>(c0);
                out[1] = static_cast<int16_t>(c1);
                return f == 0.0f && c0 == p;
            };
            colTex.resize(static_cast<size_t>(dx1 + 1) * 2u);
            rowTex.resize(static_cast<size_t>(dy1 + 1) * 2u);
            const float u0f = static_cast<float>(v0.u >> 4), u1f = static_cast<float>(v1.u >> 4);
            const float v0f = static_cast<float>(v0.v >> 4), v1f = static_cast<float>(v1.v >> 4);
            for (int x = dx0; x <= dx1; ++x)
                if (!axis(x, x0, spriteW, u0f, u1f, state.textureWidth, static_cast<uint8_t>(clamp & 3u),
                          static_cast<uint16_t>((clamp >> 4) & 0x3FFu), static_cast<uint16_t>((clamp >> 14) & 0x3FFu), &colTex[x * 2]))
                    return false;
            for (int y = dy0; y <= dy1; ++y)
                if (!axis(y, y0, spriteH, v0f, v1f, state.textureHeight, static_cast<uint8_t>((clamp >> 2) & 3u),
                          static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), &rowTex[y * 2]))
                    return false;
        }
        if ((ctx.test & (1ull << 16)) != 0u)
        {
            const PageSpan zPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, dy0, dy1, dx0, dx1);
            if (zPages.hi >= kPages || texPages.overlaps(zPages))
                return false;
        }

        // The serial cache must hold what VRAM holds (or nothing).
        const auto &view = reinterpret_cast<const TexturePageCacheView &>(serialCache);
        if (view.pageBase != UINT32_MAX &&
            std::memcmp(view.bytes.data(), vram + view.pageBase, GSMem::TexturePageCache::kPageSize) != 0)
            return false;

        // In place: replay the serial draw's texel lookups (addresses only) to
        // find the page its cache ends on and the lookup that loaded it.
        constexpr uint32_t kPageSize = GSMem::TexturePageCache::kPageSize;
        constexpr uint32_t kPageMask = ~(kPageSize - 1u);
        const uint32_t fbBlock = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        uint32_t finalBase = UINT32_MAX;
        int missY = dy0, missX = dx0;
        thread_local std::array<uint8_t, GSMem::TexturePageCache::kPageSize> preDraw;
        if (inPlace)
        {
            const uint32_t tbw = ctx.tex0.tbw;
            auto texAddr = [&](int u, int v) -> uint32_t
            {
                return row32(g_pageC32, tbp, tbw, static_cast<uint32_t>(v)).byteAddr(static_cast<uint32_t>(u));
            };
            // Sampler::sample's point() calls for pixel (x, y), in order.
            auto lookups = [&](int x, int y, uint32_t *out) -> int
            {
                const int cx0 = colTex[x * 2], cx1 = colTex[x * 2 + 1];
                const int ry0 = rowTex[y * 2], ry1 = rowTex[y * 2 + 1];
                int n = 0;
                out[n++] = texAddr(cx0, ry0);
                if (linear)
                {
                    if (cx1 != cx0)
                        out[n++] = texAddr(cx1, ry0);
                    if (ry1 != ry0)
                        out[n++] = texAddr(cx0, ry1);
                    if (cx1 != cx0 && ry1 != ry0)
                        out[n++] = texAddr(cx1, ry1);
                }
                return n;
            };
            uint32_t r[4];
            const int lastN = lookups(dx1, dy1, r);
            finalBase = r[lastN - 1] & kPageMask;
            bool found = false;
            for (int y = dy1; y >= dy0 && !found; --y)
            {
                for (int x = dx1; x >= dx0 && !found; --x)
                {
                    const int n = lookups(x, y, r);
                    for (int i = n - 1; i >= 0; --i)
                    {
                        if ((r[i] & kPageMask) == finalBase)
                            continue;
                        // The next lookup loaded the final page.
                        if (i < n - 1)
                        {
                            missY = y;
                            missX = x;
                        }
                        else if (x < dx1)
                        {
                            missY = y;
                            missX = x + 1;
                        }
                        else
                        {
                            missY = y + 1;
                            missX = dx0;
                        }
                        found = true;
                        break;
                    }
                }
            }
            // Not found: every lookup is on the final page, so the cache held
            // it from before the draw (== VRAM, checked above) or loaded it at
            // the first lookup: missY/missX stay at the first pixel.
            std::memcpy(preDraw.data(), vram + finalBase, kPageSize);
        }

        std::unique_lock<std::mutex> lock(pool->busy, std::try_to_lock);
        if (!lock.owns_lock())
            return false;
        pool->batch = &batch;
        pool->vram = vram;
        pool->remaining.store(pool->n - 1u, std::memory_order_release);
        pool->generation.fetch_add(1u, std::memory_order_acq_rel);
        pool->generation.notify_all();
        ownPoolDraw(*pool, 0u);
        uint32_t left = pool->remaining.load(std::memory_order_acquire);
        for (int spin = 0; left != 0u && spin < 4096; ++spin)
        {
            _mm_pause();
            left = pool->remaining.load(std::memory_order_acquire);
        }
        while (left != 0u)
        {
            pool->remaining.wait(left, std::memory_order_acquire);
            left = pool->remaining.load(std::memory_order_acquire);
        }
        pool->batch = nullptr;

        if (!inPlace)
        {
            // Texture pages were not written: looking up the last pixel's texels
            // through the cache leaves it on the page (and bytes) the serial draw
            // would have left it on.
            auto noPalette = [](uint8_t) -> uint32_t { return 0u; };
            auto noGeneric = [](float, float, float, uint16_t, uint16_t) -> uint32_t { return 0u; };
            drawSpriteFast(batch, vram, &serialCache, noPalette, noGeneric, true);
            return true;
        }
        // In place: the serial cache would end on the page of the last texel
        // lookup, holding that page as it was at the lookup that loaded it (the
        // pre-draw page plus the pixels written before that lookup's pixel).
        // missY/missX: that pixel; finalBase: that page.
        auto &cacheOut = reinterpret_cast<TexturePageCacheView &>(serialCache);
        std::memcpy(cacheOut.bytes.data(), preDraw.data(), kPageSize);
        for (int y = dy0; y <= missY; ++y)
        {
            const int xEnd = y < missY ? dx1 : missX - 1;
            const Row32 row = row32(g_pageC32, fbBlock, fbw, static_cast<uint32_t>(y));
            for (int x = dx0; x <= xEnd; ++x)
            {
                const uint32_t a = row.byteAddr(static_cast<uint32_t>(x));
                if ((a & kPageMask) == finalBase)
                    std::memcpy(cacheOut.bytes.data() + (a & (kPageSize - 1u)), vram + a, 4u);
            }
        }
        cacheOut.pageBase = finalBase;
        return true;
    }
}


namespace
{
    static constexpr uint32_t kDefaultDisplayWidth = 640u;
    static constexpr uint32_t kDefaultDisplayHeight = 448u;
    static constexpr uint32_t kHostFrameWidth = 640u;
    static constexpr uint32_t kHostFrameHeight = 512u;

    uint16_t encodeFramePixelPSMCT16(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
    {
        return static_cast<uint16_t>(((r >> 3) & 0x1Fu) |
                                     (((g >> 3) & 0x1Fu) << 5) |
                                     (((b >> 3) & 0x1Fu) << 10) |
                                     ((a >= 0x40u) ? 0x8000u : 0u));
    }

    void decodeDisplaySize(uint64_t display64, uint32_t &outWidth, uint32_t &outHeight)
    {
        const uint32_t dw = static_cast<uint32_t>((display64 >> 32) & 0x0FFFu);
        const uint32_t dh = static_cast<uint32_t>((display64 >> 44) & 0x07FFu);
        const uint32_t magh = static_cast<uint32_t>((display64 >> 23) & 0x0Fu);

        outWidth = (dw + 1u) / (magh + 1u);
        outHeight = dh + 1u;
        if (outWidth < 64u || outHeight < 64u)
        {
            outWidth = kDefaultDisplayWidth;
            outHeight = kDefaultDisplayHeight;
        }
        outWidth = std::min<uint32_t>(outWidth, kHostFrameWidth);
        outHeight = std::min<uint32_t>(outHeight, kHostFrameHeight);
    }

    GSFrameReg decodeDisplayFrame(uint64_t dispfb64)
    {
        GSFrameReg frame{};
        frame.fbp = static_cast<uint32_t>(dispfb64 & 0x1FFu);
        frame.fbw = static_cast<uint32_t>((dispfb64 >> 9) & 0x3Fu);
        frame.psm = static_cast<uint8_t>((dispfb64 >> 15) & 0x1Fu);
        return frame;
    }

    struct GSDisplayReadOrigin
    {
        uint32_t x = 0u;
        uint32_t y = 0u;
    };

    GSDisplayReadOrigin decodeDisplayReadOrigin(uint64_t dispfb64)
    {
        return {
            static_cast<uint32_t>((dispfb64 >> 32) & 0x7FFu),
            static_cast<uint32_t>((dispfb64 >> 43) & 0x7FFu)};
    }

    bool hasDisplaySetup(uint64_t display64, const GSFrameReg &frame)
    {
        const uint32_t dw = static_cast<uint32_t>((display64 >> 32) & 0x0FFFu);
        const uint32_t dh = static_cast<uint32_t>((display64 >> 44) & 0x07FFu);
        const uint32_t magh = static_cast<uint32_t>((display64 >> 23) & 0x0Fu);
        return frame.fbw != 0u || dw != 0u || dh != 0u || magh != 0u;
    }

    struct GSPmodeState
    {
        bool enableCrt1 = false;
        bool enableCrt2 = false;
        bool mmod = false;
        bool amod = false;
        bool slbg = false;
        uint8_t alp = 0u;
    };

    GSPmodeState decodePmode(uint64_t pmode64)
    {
        return {
            (pmode64 & 0x1ull) != 0ull,
            (pmode64 & 0x2ull) != 0ull,
            ((pmode64 >> 5) & 0x1ull) != 0ull,
            ((pmode64 >> 6) & 0x1ull) != 0ull,
            ((pmode64 >> 7) & 0x1ull) != 0ull,
            static_cast<uint8_t>((pmode64 >> 8) & 0xFFu)};
    }

    struct GSSmode2State
    {
        bool interlaced = false;
        bool frameMode = true;
    };

    GSSmode2State decodeSMode2(uint64_t smode2)
    {
        return {(smode2 & 0x1ull) != 0ull, ((smode2 >> 1) & 0x1ull) != 0ull};
    }

    // claude-gstitle: Shadow Hearts runs in interlaced field mode (SMODE2=1) but renders full
    // 448-line frames, so keeping only the even or odd lines each vsync halved the vertical
    // resolution and made the picture bounce one line up and down. All lines are shown now
    // (what an interlaced TV combines). PS2X_PRESENT_FIELDS=1 = the old per-field lines.
    bool presentFields()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_PRESENT_FIELDS");
            const bool fields = v && v[0] == '1';
            std::fprintf(stderr, "[present] interlaced field mode shown %s\n",
                         fields ? "per field (PS2X_PRESENT_FIELDS=1)" : "with all lines");
            return fields;
        }();
        return on;
    }

    void applyFieldPresentation(std::vector<uint8_t> &pixels, uint32_t width, uint32_t height, bool oddField)
    {
        if (!presentFields())
            return;
        if (pixels.empty() || width == 0u || height < 2u)
            return;
        const std::vector<uint8_t> source = pixels;
        for (uint32_t y = 0; y < height; ++y)
        {
            uint32_t sourceY = ((y >> 1u) << 1u) + (oddField ? 1u : 0u);
            if (sourceY >= height)
                sourceY = height - 1u;
            std::memcpy(pixels.data() + y * kHostFrameWidth * 4u,
                        source.data() + sourceY * kHostFrameWidth * 4u,
                        width * 4u);
        }
    }

    void normalizePresentationAlpha(std::vector<uint8_t> &pixels, uint32_t width, uint32_t height)
    {
        for (uint32_t y = 0; y < height; ++y)
        {
            uint8_t *row = pixels.data() + y * kHostFrameWidth * 4u;
            for (uint32_t x = 0; x < width; ++x)
                row[x * 4u + 3u] = 255u;
        }
    }

    uint8_t blendPresentationChannel(uint8_t src, uint8_t dst, uint32_t factor)
    {
        const int delta = static_cast<int>(src) - static_cast<int>(dst);
        return GSInternal::clampU8(static_cast<int>(dst) + ((delta * static_cast<int>(factor)) / 255));
    }

    uint32_t countNonBlackPixels(const std::vector<uint8_t> &pixels, uint32_t width, uint32_t height)
    {
        uint32_t count = 0u;
        for (uint32_t y = 0; y < height; ++y)
        {
            const uint8_t *row = pixels.data() + y * kHostFrameWidth * 4u;
            for (uint32_t x = 0; x < width; ++x)
            {
                if (row[x * 4u] != 0u || row[x * 4u + 1u] != 0u || row[x * 4u + 2u] != 0u)
                    ++count;
            }
        }
        return count;
    }
}

GSCpuBackend::GSCpuBackend()
{
    using namespace GSMem;
    static std::once_flag lookupTablesOnce;
    std::call_once(lookupTablesOnce, []()
                   { InitLookupTables(); fastras::initTables(); });
    for (size_t i = 0; i < kPsmHandlerCount; ++i)
    {
        switch (i)
        {
        case GS_PSM_CT32:
            m_readVramFuncs[i] = ReadCT32;
            m_writeVramFuncs[i] = WriteCT32;
            break;
        case GS_PSM_CT24:
            m_readVramFuncs[i] = ReadCT24;
            m_writeVramFuncs[i] = WriteCT24;
            break;
        case GS_PSM_CT16:
            m_readVramFuncs[i] = ReadCT16;
            m_writeVramFuncs[i] = WriteCT16;
            break;
        case GS_PSM_CT16S:
            m_readVramFuncs[i] = ReadCT16S;
            m_writeVramFuncs[i] = WriteCT16S;
            break;
        case GS_PSM_T8:
            m_readVramFuncs[i] = ReadP8;
            m_writeVramFuncs[i] = WriteP8;
            break;
        case GS_PSM_T8H:
            m_readVramFuncs[i] = ReadP8H;
            m_writeVramFuncs[i] = WriteP8H;
            break;
        case GS_PSM_T4:
            m_readVramFuncs[i] = ReadP4;
            m_writeVramFuncs[i] = WriteP4;
            break;
        case GS_PSM_T4HH:
            m_readVramFuncs[i] = ReadP4HH;
            m_writeVramFuncs[i] = WriteP4HH;
            break;
        case GS_PSM_T4HL:
            m_readVramFuncs[i] = ReadP4HL;
            m_writeVramFuncs[i] = WriteP4HL;
            break;
        case GS_PSM_Z32:
            m_readVramFuncs[i] = ReadZ32;
            m_writeVramFuncs[i] = WriteZ32;
            break;
        case GS_PSM_Z24:
            m_readVramFuncs[i] = ReadZ24;
            m_writeVramFuncs[i] = WriteZ24;
            break;
        case GS_PSM_Z16:
            m_readVramFuncs[i] = ReadZ16;
            m_writeVramFuncs[i] = WriteZ16;
            break;
        case GS_PSM_Z16S:
            m_readVramFuncs[i] = ReadZ16S;
            m_writeVramFuncs[i] = WriteZ16S;
            break;
        default:
            m_readVramFuncs[i] = ReadNull;
            m_writeVramFuncs[i] = WriteNull;
            break;
        }
    }
    Reset();
}

void GSCpuBackend::Initialize(uint8_t *vram, uint32_t vramSize)
{
    if (vram && vramSize < GSMem::MEMORY_SIZE)
        throw std::invalid_argument("GS CPU backend requires at least 4 MiB of VRAM");

    std::lock_guard<std::mutex> lock(m_mutex);
    m_vram = vram;
    m_vramSize = vramSize;
    ResetUnlocked();
}

void GSCpuBackend::Reset()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    ResetUnlocked();
}

void GSCpuBackend::ResetUnlocked()
{
    m_clut.fill(0u);
    m_clutCbp.fill(0u);
    m_texturePageCache.Invalidate();
    m_transfer = {};
    m_transfer.direction = 3u;
    m_transferState = {};
    m_transferState.direction = 3u;
    m_localToHostBuffer.clear();
    m_localToHostReadPos = 0u;
}

void GSCpuBackend::Submit(const GSPrimitiveBatch &batch)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_vram || batch.vertexCount == 0u)
        return;
    DrawPrimitive(batch);
}

void GSCpuBackend::DrawRowsUnlocked(const GSPrimitiveBatch &batch, uint32_t rowIndex, uint32_t rowCount,
                                    GSMem::TexturePageCache *textureCache, const uint16_t *clut)
{
    if (!m_vram || batch.vertexCount == 0u)
        return;
    t_rowIndex = rowIndex;
    t_rowCount = rowCount == 0u ? 1u : rowCount;
    t_textureCache = textureCache;
    t_clut = clut;
    DrawPrimitive(batch);
    t_rowIndex = 0u;
    t_rowCount = 1u;
    t_textureCache = nullptr;
    t_clut = nullptr;
}

void GSCpuBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_vram || (!isFourBitIndexedPsm(tex0.psm) && !isEightBitIndexedPsm(tex0.psm)))
        return;

    switch (tex0.cld)
    {
    case 0u:
    case 6u:
    case 7u:
        return;
    case 1u:
        break;
    case 2u:
        m_clutCbp[0] = tex0.cbp;
        break;
    case 3u:
        m_clutCbp[1] = tex0.cbp;
        break;
    case 4u:
        if (m_clutCbp[0] == tex0.cbp)
            return;
        m_clutCbp[0] = tex0.cbp;
        break;
    case 5u:
        if (m_clutCbp[1] == tex0.cbp)
            return;
        m_clutCbp[1] = tex0.cbp;
        break;
    default:
        return;
    }

    LoadClutUnlocked(tex0, texclut);
}

void GSCpuBackend::LoadClutUnlocked(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    const bool fourBit = isFourBitIndexedPsm(tex0.psm);
    const bool sixteenBit = tex0.cpsm == GS_PSM_CT16 || tex0.cpsm == GS_PSM_CT16S;
    const bool thirtyTwoBit = tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24;
    if (!sixteenBit && !thirtyTwoBit)
        return;

    const uint32_t entryCount = fourBit ? 16u : 256u;
    const uint32_t csaMask = sixteenBit ? 0x1Fu : 0x0Fu;
    const uint32_t destinationBase = (static_cast<uint32_t>(tex0.csa) & csaMask) << 4u;

    const bool loadCsm1Suffix = tex0.csm == 0u && thirtyTwoBit && !fourBit;
    const uint32_t firstEntry = loadCsm1Suffix ? destinationBase : 0u;

    const bool clutFast = m_vram && fastras::enabled() && (tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24);
    const bool clutDirect = t_textureCache != nullptr;
    GSMem::TexturePageCache &clutCache = t_textureCache ? *t_textureCache : m_texturePageCache;

    // claude-clutfast: CSM1 entry addresses depend only on CBP; keep them per thread.
    static const int s_clutMode = []
    {
        const char *v = std::getenv("PS2X_GS_CLUT_FAST");
        const int mode = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : 1;
        std::fprintf(stderr, "[gs-clut] CLUT load mode %d (0 = old, 1 = precomputed addresses, 2 = also read VRAM, no page copy)\n", mode);
        return mode;
    }();
    if (clutFast && tex0.csm == 0u && s_clutMode != 0)
    {
        thread_local uint32_t t_cbp = UINT32_MAX;
        thread_local bool t_onePage = false;
        thread_local uint32_t t_pageBase = 0u;
        thread_local std::array<uint16_t, 256> t_offset{};
        const uint32_t cbp = static_cast<uint32_t>(tex0.cbp);
        if (t_cbp != cbp)
        {
            t_onePage = true;
            for (uint32_t entry = 0; entry < 256u; ++entry)
            {
                const uint32_t sourceIndex = swizzleClutIndexCSM1(entry);
                const uint32_t byteAddr = fastras::row32(fastras::g_pageC32, cbp, 1u, sourceIndex >> 4u).byteAddr(sourceIndex & 0x0Fu);
                const uint32_t base = byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u);
                if (entry == 0u)
                    t_pageBase = base;
                else if (base != t_pageBase)
                    t_onePage = false;
                t_offset[entry] = static_cast<uint16_t>(byteAddr - base);
            }
            t_cbp = cbp;
        }
        if (t_onePage)
        {
            // The first entry read decides the page, exactly as the loop below does.
            const uint32_t firstAddr = t_pageBase + t_offset[firstEntry];
            const uint8_t *page;
            if (clutDirect)
                page = m_vram + t_pageBase;
            else if (s_clutMode >= 2)
            {
                // Mode 2: read VRAM itself instead of copying the page into the GS thread's
                // one-page cache, and drop that cache so later reads copy fresh pages.
                clutCache.Invalidate();
                page = m_vram + t_pageBase;
            }
            else
                page = clutCache.Resolve(m_vram, firstAddr) - t_offset[firstEntry];
            const uint32_t mask = tex0.cpsm == GS_PSM_CT24 ? 0x00FFFFFFu : 0xFFFFFFFFu;
            for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
            {
                const uint32_t raw = fastras::load32(page + t_offset[entry]) & mask;
                const uint32_t destination = (loadCsm1Suffix ? entry : destinationBase + entry) & 0x0FFu;
                m_clut[destination] = static_cast<uint16_t>(raw & 0xFFFFu);
                m_clut[destination + 256u] = static_cast<uint16_t>(raw >> 16u);
            }
            return;
        }
    }
    const uint8_t *clutPage = nullptr;
    uint32_t clutPageBase = 0u;
    for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
    {
        uint32_t sourceX = 0u;
        uint32_t sourceY = 0u;
        uint32_t sourceWidth = 1u;

        if (tex0.csm == 0u)
        {
            const uint32_t sourceIndex = swizzleClutIndexCSM1(entry);
            sourceX = sourceIndex & 0x0Fu;
            sourceY = sourceIndex >> 4u;
        }
        else
        {
            sourceWidth = texclut.cbw != 0u ? static_cast<uint32_t>(texclut.cbw) : 1u;
            sourceX = (static_cast<uint32_t>(texclut.cou) << 4u) + entry;
            sourceY = static_cast<uint32_t>(texclut.cov);
        }

        uint32_t raw;
        if (clutFast)
        {
            // claude-gsraster: same read as ReadTextureVramUnlocked, swizzle computed inline.
            const uint32_t byteAddr = fastras::row32(fastras::g_pageC32, tex0.cbp, sourceWidth, sourceY).byteAddr(sourceX);
            if (clutPage == nullptr || (byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u)) != clutPageBase)
            {
                // One cache lookup per page: Resolve returns the same page copy
                // (and leaves the cache in the same state) for every address in
                // the page until the next miss, which only another page causes.
                clutPageBase = byteAddr & ~(GSMem::TexturePageCache::kPageSize - 1u);
                clutPage = (clutDirect ? m_vram + byteAddr : clutCache.Resolve(m_vram, byteAddr)) - (byteAddr - clutPageBase);
            }
            raw = fastras::load32(clutPage + (byteAddr - clutPageBase));
            if (tex0.cpsm == GS_PSM_CT24)
                raw &= 0x00FFFFFFu;
        }
        else
        {
            raw = ReadTextureVramUnlocked(tex0.cpsm, tex0.cbp, sourceWidth, sourceX, sourceY);
        }
        const uint32_t destination = (loadCsm1Suffix ? entry : destinationBase + entry) & (sixteenBit ? 0x1FFu : 0x0FFu);
        if (sixteenBit)
        {
            m_clut[destination] = static_cast<uint16_t>(raw);
        }
        else
        {
            m_clut[destination] = static_cast<uint16_t>(raw & 0xFFFFu);
            m_clut[destination + 256u] = static_cast<uint16_t>(raw >> 16u);
        }
    }
}

void GSCpuBackend::Flush()
{
    // CPU backend is immediate. GPU backends may submit command buffers here.
}

void GSCpuBackend::TextureFlush()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_texturePageCache.Invalidate();
}

void GSCpuBackend::Sync(GSSyncReason)
{
    // CPU backend is immediate. GPU backends may wait on fences/readbacks here.
}

uint32_t GSCpuBackend::ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return ReadVramUnlocked(psm, base, bw, x, y);
}

uint32_t GSCpuBackend::ReadVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    if (!m_vram)
        return 0u;
    return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);
}

uint32_t GSCpuBackend::ReadTextureVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y)
{
    if (!m_vram)
        return 0u;

    // claude-gsraster: parallel runs never sample pages written earlier in the
    // run (the frontend joins first), so their page cache always holds what
    // VRAM holds; read VRAM directly instead of copying 8 KB pages on every
    // miss. The serial path keeps its cache (it can lag VRAM until TEXFLUSH).
    if (t_textureCache && fastras::enabled())
    {
        // claude-gstitle: the palette-in-alpha formats (title screen emblem layers) and CT32
        // read with the swizzle computed inline instead of through the function table. Same
        // address math as PixelStorageTraits::Read (PageTableC32, MEMORY_SIZE wrap).
        // PS2X_GS_TITLE_FAST=0 = function table.
        if (fastras::titleFast())
        {
            constexpr uint32_t kMask8 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
            switch (psm)
            {
            case GS_PSM_T4HH:
                return (m_vram[(fastras::row32(fastras::g_pageC32, base, bw, y).pixel(x) * 4u + 3u) & kMask8] >> 4u) & 0x0Fu;
            case GS_PSM_T4HL:
                return m_vram[(fastras::row32(fastras::g_pageC32, base, bw, y).pixel(x) * 4u + 3u) & kMask8] & 0x0Fu;
            case GS_PSM_T8H:
                return m_vram[(fastras::row32(fastras::g_pageC32, base, bw, y).pixel(x) * 4u + 3u) & kMask8];
            case GS_PSM_CT32:
                return fastras::load32(m_vram + fastras::row32(fastras::g_pageC32, base, bw, y).byteAddr(x));
            default:
                break;
            }
        }
        return m_readVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y);
    }
    GSMem::TexturePageCache &cache = t_textureCache ? *t_textureCache : m_texturePageCache;
    return GSMem::ReadTexture(cache, m_vram, psm, base, bw, x, y);
}

void GSCpuBackend::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    WriteVramUnlocked(psm, base, bw, x, y, value);
}

void GSCpuBackend::WriteVramUnlocked(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    if (!m_vram)
        return;
    m_writeVramFuncs[psm & 0x3Fu](m_vram, base, bw, x, y, value);
}

void GSCpuBackend::SnapshotVram(std::vector<uint8_t> &out) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_vram || m_vramSize == 0u)
    {
        out.clear();
        return;
    }
    out.resize(m_vramSize);
    std::memcpy(out.data(), m_vram, m_vramSize);
}

GSTransferSnapshot GSCpuBackend::GetTransferSnapshot() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    GSTransferSnapshot result = m_transferState;
    result.localToHostPendingBytes = m_localToHostReadPos < m_localToHostBuffer.size()
                                         ? m_localToHostBuffer.size() - m_localToHostReadPos
                                         : 0u;
    return result;
}

void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch)
{
    const GSDrawState &state = batch.state;
    if (state.prim.tme && (isFourBitIndexedPsm(state.context.tex0.psm) ||
                           isEightBitIndexedPsm(state.context.tex0.psm)))
        t_paletteValid = {};
    const auto &ctx = state.context;
    PS2_IF_AGRESSIVE_LOGS({
        const uint32_t primitiveIndex = s_debugPrimitiveCount.fetch_add(1u, std::memory_order_relaxed);
        if (primitiveIndex < 64u)
        {
            std::cout << "[gs:prim] idx=" << primitiveIndex
                      << " type=" << static_cast<uint32_t>(state.prim.type)
                      << " tme=" << static_cast<uint32_t>(state.prim.tme)
                      << " abe=" << static_cast<uint32_t>(state.prim.abe)
                      << " fst=" << static_cast<uint32_t>(state.prim.fst)
                      << " ctxt=" << static_cast<uint32_t>(state.prim.ctxt)
                      << " fbp=" << ctx.frame.fbp
                      << " fbw=" << ctx.frame.fbw
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.frame.psm) << std::dec
                      << " tex0=("
                      << "tbp0=" << ctx.tex0.tbp0
                      << " tbw=" << static_cast<uint32_t>(ctx.tex0.tbw)
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.psm) << std::dec
                      << " tw=" << static_cast<uint32_t>(ctx.tex0.tw)
                      << " th=" << static_cast<uint32_t>(ctx.tex0.th)
                      << " tcc=" << static_cast<uint32_t>(ctx.tex0.tcc)
                      << " tfx=" << static_cast<uint32_t>(ctx.tex0.tfx)
                      << " cbp=" << ctx.tex0.cbp
                      << " cpsm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.cpsm) << std::dec
                      << " csm=" << static_cast<uint32_t>(ctx.tex0.csm)
                      << " csa=" << static_cast<uint32_t>(ctx.tex0.csa)
                      << ")"
                      << " texclut=("
                      << "cbw=" << static_cast<uint32_t>(state.texclut.cbw)
                      << " cou=" << static_cast<uint32_t>(state.texclut.cou)
                      << " cov=" << state.texclut.cov
                      << ")"
                      << " ofx=" << (ctx.xyoffset.ofx >> 4)
                      << " ofy=" << (ctx.xyoffset.ofy >> 4)
                      << " scissor=(" << ctx.scissor.x0
                      << "," << ctx.scissor.y0
                      << ")-(" << ctx.scissor.x1
                      << "," << ctx.scissor.y1 << ")"
                      << " test=0x" << std::hex << ctx.test
                      << " alpha=0x" << ctx.alpha
                      << std::dec
                      << " v0=(" << batch.vertices[0].x << "," << batch.vertices[0].y << ")"
                      << " uv0=(" << (batch.vertices[0].u >> 4) << "," << (batch.vertices[0].v >> 4) << ")"
                      << " stq0=(" << batch.vertices[0].s << "," << batch.vertices[0].t << "," << batch.vertices[0].q << ")"
                      << " v1=(" << batch.vertices[1].x << "," << batch.vertices[1].y << ")"
                      << " uv1=(" << (batch.vertices[1].u >> 4) << "," << (batch.vertices[1].v >> 4) << ")"
                      << " stq1=(" << batch.vertices[1].s << "," << batch.vertices[1].t << "," << batch.vertices[1].q << ")"
                      << " v2=(" << batch.vertices[2].x << "," << batch.vertices[2].y << ")"
                      << " uv2=(" << (batch.vertices[2].u >> 4) << "," << (batch.vertices[2].v >> 4) << ")"
                      << " stq2=(" << batch.vertices[2].s << "," << batch.vertices[2].t << "," << batch.vertices[2].q << ")"
                      << " rgba0=(" << static_cast<uint32_t>(batch.vertices[0].r) << ","
                      << static_cast<uint32_t>(batch.vertices[0].g) << ","
                      << static_cast<uint32_t>(batch.vertices[0].b) << ","
                      << static_cast<uint32_t>(batch.vertices[0].a) << ")"
                      << " rgba1=(" << static_cast<uint32_t>(batch.vertices[1].r) << ","
                      << static_cast<uint32_t>(batch.vertices[1].g) << ","
                      << static_cast<uint32_t>(batch.vertices[1].b) << ","
                      << static_cast<uint32_t>(batch.vertices[1].a) << ")"
                      << " rgba2=(" << static_cast<uint32_t>(batch.vertices[2].r) << ","
                      << static_cast<uint32_t>(batch.vertices[2].g) << ","
                      << static_cast<uint32_t>(batch.vertices[2].b) << ","
                      << static_cast<uint32_t>(batch.vertices[2].a) << ")"
                      << std::endl;
        }
    });

    PS2_IF_AGRESSIVE_LOGS({
        if ((state.prim.ctxt != 0u || ctx.frame.fbp == 150u) &&
            s_debugContext1PrimitiveCount.fetch_add(1u, std::memory_order_relaxed) < 32u)
        {
            std::cout << "[gs:copy-prim]"
                      << " type=" << static_cast<uint32_t>(state.prim.type)
                      << " tme=" << static_cast<uint32_t>(state.prim.tme)
                      << " abe=" << static_cast<uint32_t>(state.prim.abe)
                      << " fst=" << static_cast<uint32_t>(state.prim.fst)
                      << " ctxt=" << static_cast<uint32_t>(state.prim.ctxt)
                      << " fbp=" << ctx.frame.fbp
                      << " fbw=" << ctx.frame.fbw
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.frame.psm) << std::dec
                      << " tex0=("
                      << "tbp0=" << ctx.tex0.tbp0
                      << " tbw=" << static_cast<uint32_t>(ctx.tex0.tbw)
                      << " psm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.psm) << std::dec
                      << " tcc=" << static_cast<uint32_t>(ctx.tex0.tcc)
                      << " tfx=" << static_cast<uint32_t>(ctx.tex0.tfx)
                      << " cbp=" << ctx.tex0.cbp
                      << " cpsm=0x" << std::hex << static_cast<uint32_t>(ctx.tex0.cpsm) << std::dec
                      << " csm=" << static_cast<uint32_t>(ctx.tex0.csm)
                      << " csa=" << static_cast<uint32_t>(ctx.tex0.csa)
                      << ")"
                      << " texclut=("
                      << "cbw=" << static_cast<uint32_t>(state.texclut.cbw)
                      << " cou=" << static_cast<uint32_t>(state.texclut.cou)
                      << " cov=" << state.texclut.cov
                      << ")"
                      << " ofx=" << (ctx.xyoffset.ofx >> 4)
                      << " ofy=" << (ctx.xyoffset.ofy >> 4)
                      << " scissor=(" << ctx.scissor.x0
                      << "," << ctx.scissor.y0
                      << ")-(" << ctx.scissor.x1
                      << "," << ctx.scissor.y1 << ")"
                      << " test=0x" << std::hex << ctx.test
                      << " alpha=0x" << ctx.alpha
                      << std::dec << std::endl;
        }
    });

    switch (state.prim.type)
    {
    case GS_PRIM_SPRITE:
        DrawSprite(batch);
        break;
    case GS_PRIM_TRIANGLE:
    case GS_PRIM_TRISTRIP:
    case GS_PRIM_TRIFAN:
        DrawTriangle(batch);
        break;
    case GS_PRIM_LINE:
    case GS_PRIM_LINESTRIP:
        DrawLine(batch);
        break;
    case GS_PRIM_POINT:
    {
        const GSVertex &v = batch.vertices[0];
        const auto &ctx = state.context;
        int px = static_cast<int>(v.x) - (ctx.xyoffset.ofx >> 4);
        int py = static_cast<int>(v.y) - (ctx.xyoffset.ofy >> 4);
        WritePixel(state, px, py, static_cast<u32>(v.z), v.r, v.g, v.b, v.a, v.fog);
        break;
    }
    default:
        break;
    }
}

void GSCpuBackend::WritePixel(const GSDrawState &state, int x, int y, int z, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t fog, bool depthAlreadyTested)
{
    if (!rowIsMine(y))
        return;
    const auto &ctx = state.context;
    if (x < ctx.scissor.x0 || x > ctx.scissor.x1 || y < ctx.scissor.y0 || y > ctx.scissor.y1)
        return;

    if (state.prim.fge)
    {
        const uint32_t inverseFog = 255u - fog;
        auto applyFog = [&](uint8_t input, uint8_t fogColor) -> uint8_t
        {
            return static_cast<uint8_t>(((static_cast<uint32_t>(fog) * input) >> 8) + ((inverseFog * fogColor) >> 8));
        };

        r = applyFog(r, state.fogR);
        g = applyFog(g, state.fogG);
        b = applyFog(b, state.fogB);
    }

    const u32 fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    const u32 fbw = std::max<u32>(ctx.frame.fbw, 1u);
    const u32 fpsm = ctx.frame.psm;
    const u32 zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    const u32 zpsm = ctx.zbuf.psm;
    const bool fpsmIs16 = fpsm == GS_PSM_CT16 || fpsm == GS_PSM_CT16S || fpsm == GS_PSM_Z16 || fpsm == GS_PSM_Z16S; // == bitsPerPixel(fpsm) == 16

    const PixelWriteMask writeMask = classifyAlphaTest(ctx.test, a, static_cast<uint8_t>(fpsm));
    if (!writeMask.writesAnything())
    {
        return;
    }

    const bool alphaBlendEnabled = state.prim.abe;
    const bool preserveDestinationAlpha = writeMask.writeRgb && !writeMask.writeAlpha && fpsm == GS_PSM_CT32;
    const bool destinationAlphaTestNeedsRead = ((ctx.test >> 14) & 0x1u) != 0u && (fpsm == GS_PSM_CT32 || fpsm == GS_PSM_CT16 || fpsm == GS_PSM_CT16S);

    // small optimization, avoid reading the framebuffer for simple draws
    // TODO: only one address lookup for rmw
    const bool frmw = destinationAlphaTestNeedsRead || (writeMask.writesFramebuffer() && ((ctx.frame.fbmsk != 0) || alphaBlendEnabled || preserveDestinationAlpha));

    u32 rawFramebufferPixel = 0;
    u32 fbrgba = 0;
    if (frmw)
    {
        rawFramebufferPixel = ReadVramUnlocked(fpsm, fbp, fbw, x, y);
        fbrgba = rawFramebufferPixel;

        if (fpsmIs16)
        {
            fbrgba = Rgba5551ToRgba8888(fbrgba);
        }
        else if (fpsm == GS_PSM_CT24)
        {
            // The GS supplies 0x80 as destination alpha for RGB24 blending.
            fbrgba |= 0x80000000u;
        }
    }

    if (!passesDestinationAlphaTest(ctx.test, static_cast<uint8_t>(fpsm), rawFramebufferPixel))
    {
        return;
    }

    const bool depthTestEnabled = (ctx.test & (1ull << 16)) != 0u;
    if (depthTestEnabled && !depthAlreadyTested)
    {
        const uint32_t ztestMethod = static_cast<uint32_t>((ctx.test >> 17) & 3u);
        if (ztestMethod == 0u)
            return;
        if (ztestMethod >= 2u)
        {
            const uint32_t storedZ = ReadVramUnlocked(zpsm, zbp, fbw, x, y);
            if (static_cast<uint32_t>(z) < storedZ ||
                (ztestMethod == 3u && static_cast<uint32_t>(z) == storedZ))
                return;
        }
    }

    if (writeMask.writesFramebuffer())
    {
        const u8 srcR = r;
        const u8 srcG = g;
        const u8 srcB = b;

        if (state.prim.abe)
        {
            uint8_t dr = fbrgba & 0xFF;
            uint8_t dg = (fbrgba >> 8) & 0xFF;
            uint8_t db = (fbrgba >> 16) & 0xFF;
            uint8_t da = (fbrgba >> 24) & 0xFF;

            // PABE disables alpha blending when the source alpha MSB is clear.
            if (!(state.pabe && (a & 0x80u) == 0u))
            {
                uint64_t alphaReg = ctx.alpha;
                uint8_t asel = alphaReg & 3;
                uint8_t bsel = (alphaReg >> 2) & 3;
                uint8_t csel = (alphaReg >> 4) & 3;
                uint8_t dsel = (alphaReg >> 6) & 3;
                uint8_t fix = static_cast<uint8_t>((alphaReg >> 32) & 0xFF);

                auto pickRGB = [&](uint8_t sel, int cs, int cd) -> int
                {
                    if (sel == 0)
                        return cs;
                    if (sel == 1)
                        return cd;
                    return 0;
                };
                int cAlpha = (csel == 0) ? a : (csel == 1) ? da
                                                           : fix;

                r = clampU8(((pickRGB(asel, r, dr) - pickRGB(bsel, r, dr)) * cAlpha >> 7) + pickRGB(dsel, r, dr));
                g = clampU8(((pickRGB(asel, g, dg) - pickRGB(bsel, g, dg)) * cAlpha >> 7) + pickRGB(dsel, g, dg));
                b = clampU8(((pickRGB(asel, b, db) - pickRGB(bsel, b, db)) * cAlpha >> 7) + pickRGB(dsel, b, db));
            }
            else
            {
                r = srcR;
                g = srcG;
                b = srcB;
            }
        }

        if (writeMask.writeAlpha && (ctx.fba & 0x1ull) != 0ull && ctx.frame.psm != GS_PSM_CT24)
        {
            a = static_cast<uint8_t>(a | 0x80u);
        }

        u32 pixel = pack32(r, g, b, a);

        if (ctx.frame.fbmsk != 0)
        {
            pixel = (pixel & ~ctx.frame.fbmsk) | (fbrgba & ctx.frame.fbmsk);
        }

        if (preserveDestinationAlpha)
        {
            pixel = (pixel & 0x00FFFFFFu) | (fbrgba & 0xFF000000u);
        }

        // format conversion
        if (fpsmIs16)
        {
            pixel = Rgba8888ToRgba5551(pixel);
        }

        WriteVramUnlocked(fpsm, fbp, fbw, x, y, pixel);
    }

    if (depthTestEnabled && writeMask.writeDepth && !ctx.zbuf.zmask)
    {
        WriteVramUnlocked(zpsm, zbp, fbw, x, y, z);
    }
}

uint32_t GSCpuBackend::LookupCLUT(const GSDrawState &state,
                                  uint8_t index,
                                  uint8_t cpsm,
                                  uint8_t csm,
                                  uint8_t csa,
                                  uint8_t sourcePsm)
{
    const bool sixteenBit = cpsm == GS_PSM_CT16 || cpsm == GS_PSM_CT16S;
    const uint32_t csaMask = sixteenBit ? 0x1Fu : 0x0Fu;
    const uint32_t clutBase = (static_cast<uint32_t>(csa) & csaMask) << 4u;
    const uint32_t sourceIndex = isFourBitIndexedPsm(sourcePsm)
                                     ? (static_cast<uint32_t>(index) & 0x0Fu)
                                     : static_cast<uint32_t>(index);

    uint32_t clutIndex = (clutBase + sourceIndex) & (sixteenBit ? 0x1FFu : 0x0FFu);
    if (!sixteenBit && csm == 0u && isEightBitIndexedPsm(sourcePsm))
    {
        const uint32_t block = std::min((sourceIndex & 0xF0u) + clutBase, 240u);
        clutIndex = block + (sourceIndex & 0x0Fu);
    }

    const uint16_t *clut = t_clut ? t_clut : m_clut.data();
    switch (cpsm)
    {
    case GS_PSM_CT32:
    {
        const uint32_t raw = static_cast<uint32_t>(clut[clutIndex]) | (static_cast<uint32_t>(clut[clutIndex + 256u]) << 16u);
        return applyTexa(state.texa, cpsm, raw);
    }
    case GS_PSM_CT24:
    {
        const uint32_t raw = static_cast<uint32_t>(clut[clutIndex]) | (static_cast<uint32_t>(clut[clutIndex + 256u]) << 16u);
        return applyTexa(state.texa, cpsm, raw & 0x00FFFFFFu);
    }
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
        return applyTexa(state.texa, cpsm, Rgba5551ToRgba8888(clut[clutIndex]));
    default:
        break;
    }

    return 0xFFFF00FFu;
}

uint32_t GSCpuBackend::SampleTexture(const GSDrawState &state, float s, float t, float q, uint16_t u, uint16_t v)
{
    const auto &ctx = state.context;
    const auto &tex = ctx.tex0;

    const int texW = state.textureWidth;
    const int texH = state.textureHeight;
    const uint64_t clamp = ctx.clamp;
    const uint8_t wrapU = static_cast<uint8_t>(clamp & 0x3u);
    const uint8_t wrapV = static_cast<uint8_t>((clamp >> 2) & 0x3u);
    const uint16_t minU = static_cast<uint16_t>((clamp >> 4) & 0x3FFu);
    const uint16_t maxU = static_cast<uint16_t>((clamp >> 14) & 0x3FFu);
    const uint16_t minV = static_cast<uint16_t>((clamp >> 24) & 0x3FFu);
    const uint16_t maxV = static_cast<uint16_t>((clamp >> 34) & 0x3FFu);

    float texUf, texVf;
    if (state.prim.fst)
    {
        texUf = static_cast<float>(u) / 16.0f;
        texVf = static_cast<float>(v) / 16.0f;
    }
    else
    {
        const float invQ = 1.0f / fabsQ(q);
        texUf = s * invQ * static_cast<float>(texW);
        texVf = t * invQ * static_cast<float>(texH);
    }

    auto wrappedU = [&](int x) { return wrapTextureCoordinate(x, texW, wrapU, minU, maxU); };
    auto wrappedV = [&](int y) { return wrapTextureCoordinate(y, texH, wrapV, minV, maxV); };
    // claude-gstitle: palette-alpha texels (title screen layers) fetched inline, same read as
    // ReadTextureVramUnlocked's parallel-run path.
    const bool inlinePal = t_textureCache && m_vram && fastras::enabled() && fastras::titleFast() &&
                           (tex.psm == GS_PSM_T4HH || tex.psm == GS_PSM_T4HL || tex.psm == GS_PSM_T8H);
    const uint32_t palShift = tex.psm == GS_PSM_T4HH ? 4u : 0u;
    const uint32_t palMask = tex.psm == GS_PSM_T8H ? 0xFFu : 0x0Fu;
    auto samplePoint = [&](int sampleU, int sampleV) -> uint32_t
    {
        const u32 out = inlinePal
                            ? (static_cast<uint32_t>(m_vram[(fastras::row32(fastras::g_pageC32, tex.tbp0, tex.tbw, static_cast<uint32_t>(sampleV))
                                                                 .pixel(static_cast<uint32_t>(sampleU)) * 4u + 3u) &
                                                            static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u)]) >> palShift) & palMask
                            : ReadTextureVramUnlocked(tex.psm, tex.tbp0, tex.tbw, sampleU, sampleV);

        switch (tex.psm)
        {
        case GS_PSM_CT32:
        case GS_PSM_Z32:
        case GS_PSM_CT24:
        case GS_PSM_Z24:
            return applyTexa(state.texa, tex.psm, out);
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
            return applyTexa(state.texa, tex.psm, Rgba5551ToRgba8888(out));
        case GS_PSM_T8:
        case GS_PSM_T8H:
        case GS_PSM_T4:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
        {
            const uint8_t index = static_cast<uint8_t>(out);
            const uint64_t bit = 1ull << (index & 63u);
            uint64_t &valid = t_paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                t_paletteColors[index] = LookupCLUT(state, index, tex.cpsm, tex.csm, tex.csa, tex.psm);
                valid |= bit;
            }
            return t_paletteColors[index];
        }
        }

        return 0xFFFF00FFu;
    };

    if (!state.linearFilter)
    {
        return samplePoint(wrappedU(static_cast<int>(texUf)), wrappedV(static_cast<int>(texVf)));
    }

    const float sampleU = texUf - 0.5f;
    const float sampleV = texVf - 0.5f;
    const int u0 = static_cast<int>(std::floor(sampleU));
    const int v0 = static_cast<int>(std::floor(sampleV));
    const int u1 = u0 + 1;
    const int v1 = v0 + 1;
    const float fx = sampleU - static_cast<float>(u0);
    const float fy = sampleV - static_cast<float>(v0);

    const int x0 = wrappedU(u0), x1 = wrappedU(u1);
    const int y0 = wrappedV(v0), y1 = wrappedV(v1);
    const uint32_t c00 = samplePoint(x0, y0);
    const uint32_t c10 = x1 == x0 ? c00 : samplePoint(x1, y0);
    const uint32_t c01 = y1 == y0 ? c00 : samplePoint(x0, y1);
    const uint32_t c11 = x1 == x0 ? c01 : (y1 == y0 ? c10 : samplePoint(x1, y1));

    return bilinearRgba(c00, c10, c01, c11, fx, fy);
}

static bool prepareTextureAxis(std::vector<TextureCoordinate>& results, int first, int last,
                               int origin, int span, float from, float to, int size, bool fixed,
                               bool linear, uint8_t wrap, uint16_t regionMin, uint16_t regionMax)
{
    if (!std::isfinite(from) || !std::isfinite(to) || size <= 0 ||
        std::fabs(from) > 1000000.0f || std::fabs(to) > 1000000.0f)
        return false;
    results.reserve(last - first + 1);
    for (int px = first; px <= last; ++px)
    {
        const float position = (static_cast<float>(px - origin) + 0.5f) / static_cast<float>(span);
        const float uv = from + (to - from) * position;
        const float sampled = fixed
            ? static_cast<float>(clampInt(static_cast<int>(uv * 16.0f + 0.5f), 0, 0xFFFF)) / 16.0f
            : (uv / static_cast<float>(size)) * static_cast<float>(size);
        const float center = sampled - (linear ? 0.5f : 0.0f);
        const int start = linear ? static_cast<int>(std::floor(center)) : static_cast<int>(center);
        auto wrapped = [&](int value) {
            return static_cast<uint32_t>(wrapTextureCoordinate(value, size, wrap, regionMin, regionMax));
        };
        results.push_back({wrapped(start), wrapped(start + static_cast<int>(linear)),
                           linear ? center - static_cast<float>(start) : 0.0f});
    }
    return true;
}

static std::pair<uint32_t, uint32_t> axisRange(const std::vector<TextureCoordinate>& axis)
{
    uint32_t first = UINT32_MAX, last = 0;
    for (const auto& entry : axis)
    {
        first = std::min({first, entry.first, entry.second});
        last = std::max({last, entry.first, entry.second});
    }
    return {first, last};
}

static std::optional<SpriteDraw> prepareGpuSpriteAll(const GSPrimitiveBatch& batch)
{
    if (!usingGpuReplay() || batch.vertexCount < 2 || batch.state.prim.type != GS_PRIM_SPRITE)
        return std::nullopt;
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;
    u32 z1 = static_cast<u32>(v1.z);

    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);

    const int unclippedX0 = x0;
    const int unclippedY0 = y0;
    const int spanX = std::max(1, x1 - x0);
    const int spanY = std::max(1, y1 - y0);
    const int unclippedX1 = unclippedX0 + spanX - 1;
    const int unclippedY1 = unclippedY0 + spanY - 1;

    // If the sprite rectangle is fully outside scissor, nothing should render.
    if (unclippedX1 < ctx.scissor.x0 || unclippedX0 > ctx.scissor.x1 ||
        unclippedY1 < ctx.scissor.y0 || unclippedY0 > ctx.scissor.y1)
        return std::nullopt;

    const int drawX0 = clampInt(unclippedX0, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY0 = clampInt(unclippedY0, ctx.scissor.y0, ctx.scissor.y1);
    const int drawX1 = clampInt(unclippedX1, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY1 = clampInt(unclippedY1, ctx.scissor.y0, ctx.scissor.y1);

    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;

    const bool textured = state.prim.tme;
    if (!state.prim.fge &&
        (ctx.frame.psm == GS_PSM_CT32 || ctx.frame.psm == GS_PSM_CT24))
    {
        const uint32_t pitch = std::max(1u, static_cast<uint32_t>(ctx.frame.fbw));
        const uint32_t width = static_cast<uint32_t>(drawX1 - drawX0 + 1);
        const uint32_t height = static_cast<uint32_t>(drawY1 - drawY0 + 1);
        const bool useDepth = (ctx.test & (1ull << 16)) != 0;
        const uint32_t depthTest = useDepth ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
        const auto writes = textured ? PixelWriteMask{} : classifyAlphaTest(ctx.test, a, ctx.frame.psm);
        const bool writeDepth = useDepth && writes.writeDepth && !ctx.zbuf.zmask;
        const bool touchesDepth = depthTest >= 2u || writeDepth;
        const bool frame24 = ctx.frame.psm == GS_PSM_CT24;
        const bool depth24 = ctx.zbuf.psm == GS_PSM_Z24;
        const bool depthSupported = depth24 || ctx.zbuf.psm == GS_PSM_Z32;
        if (drawX0 >= 0 && drawY0 >= 0 && static_cast<uint32_t>(drawX1) < pitch * 64u &&
            width <= 2048u && height <= 2048u && width * height >= 16384u && depthTest != 0u && writes.writesAnything() &&
            (!touchesDepth || depthSupported))
        {
            // Reject aliased color/depth or wrapped surfaces. In those cases
            // pixel ordering across shader invocations would matter.
            const uint32_t first = (static_cast<uint32_t>(drawY0) >> 5) * pitch +
                                   (static_cast<uint32_t>(drawX0) >> 6);
            const uint32_t last = (static_cast<uint32_t>(drawY1) >> 5) * pitch +
                                  (static_cast<uint32_t>(drawX1) >> 6);
            const uint32_t frame = ctx.frame.fbp;
            const uint32_t depth = ctx.zbuf.zbp;
            const bool safePages = frame + last < 512u &&
                (!touchesDepth || (depth + last < 512u &&
                   (frame + last < depth + first || depth + last < frame + first)));
            if (safePages)
            {
                const bool blend = state.prim.abe && (textured || !(state.pabe && (a & 0x80u) == 0u));
                uint32_t mask = ctx.frame.fbmsk;
                if (frame24 || !writes.writeAlpha) mask |= 0xff000000u;
                const uint32_t flags = (writes.writesFramebuffer() ? 1u : 0u) |
                    (writeDepth ? 2u : 0u) | (blend ? 4u : 0u) | (frame24 ? 8u : 0u) |
                    (depth24 ? 16u : 0u) | (!frame24 && ((ctx.test >> 14) & 1u) ? 32u : 0u) |
                    (((ctx.test >> 15) & 1u) ? 64u : 0u) |
                    (!frame24 && writes.writeAlpha && (ctx.fba & 1u) ? 128u : 0u);
                SpriteDraw job{{static_cast<uint32_t>(drawX0), static_cast<uint32_t>(drawY0),
                    width, height, frame, depth, pitch, pack32(r, g, b, a), z1, mask,
                    alphaMode, alphaFix, flags, depthTest}, {}, {}};
                if (!textured) return job;
                const auto& tex = ctx.tex0;
                const bool tex16 = tex.psm == GS_PSM_CT16;
                const bool tex24 = tex.psm == GS_PSM_CT24;
                if (!tex16 && !tex24 && tex.psm != GS_PSM_CT32) return std::nullopt;
                const bool fixed = state.prim.fst;
                const float q0 = fabsQ(v0.q);
                const float q1 = fabsQ(v1.q);
                const float u0 = fixed ? static_cast<float>(v0.u >> 4) : (v0.s / q0) * state.textureWidth;
                const float u1 = fixed ? static_cast<float>(v1.u >> 4) : (v1.s / q1) * state.textureWidth;
                const float v0f = fixed ? static_cast<float>(v0.v >> 4) : (v0.t / q0) * state.textureHeight;
                const float v1f = fixed ? static_cast<float>(v1.v >> 4) : (v1.t / q1) * state.textureHeight;
                const uint64_t clamp = ctx.clamp;
                if (!prepareTextureAxis(job.u, drawX0, drawX1, unclippedX0, spanX, u0, u1,
                        state.textureWidth, fixed, state.linearFilter,
                        clamp & 3u, (clamp >> 4) & 1023u, (clamp >> 14) & 1023u) ||
                    !prepareTextureAxis(job.v, drawY0, drawY1, unclippedY0, spanY, v0f, v1f,
                        state.textureHeight, fixed, state.linearFilter,
                        (clamp >> 2) & 3u, (clamp >> 24) & 1023u, (clamp >> 34) & 1023u))
                    return std::nullopt;
                const auto [umin, umax] = axisRange(job.u);
                const auto [vmin, vmax] = axisRange(job.v);
                const uint32_t yshift = tex16 ? 6u : 5u;
                const uint32_t textureFirst = (tex.tbp0 >> 5) + (vmin >> yshift) * tex.tbw + (umin >> 6);
                const uint32_t textureLast = (tex.tbp0 >> 5) + (vmax >> yshift) * tex.tbw +
                                             (umax >> 6) + ((tex.tbp0 & 31u) != 0u);
                auto disjoint = [&](uint32_t page) {
                    return textureLast < page + first || page + last < textureFirst;
                };
                if (textureLast >= 512u || !disjoint(frame) || (touchesDepth && !disjoint(depth)))
                    return std::nullopt;
                job.params.textureBlock = tex.tbp0;
                job.params.texturePitch = tex.tbw;
                job.params.textureMode = 1u | (state.linearFilter ? 2u : 0u) | (tex24 ? 4u : 0u) |
                    (tex16 ? 8u : 0u) | (tex.tcc ? 16u : 0u) | (static_cast<uint32_t>(tex.tfx) << 5) |
                    (state.pabe ? 128u : 0u);
                job.params.textureAlpha = static_cast<uint32_t>(state.texa.ta0) |
                    (static_cast<uint32_t>(state.texa.ta1) << 8) | (state.texa.aem ? 65536u : 0u);
                job.params.alphaTest = static_cast<uint32_t>(ctx.test);
                return job;
            }
        }
    }

    return std::nullopt;
}

void GSCpuBackend::DrawSprite(const GSPrimitiveBatch &batch)
{
    if (t_rowCount == 1u)
    {
        if (const auto job = prepareGpuSprite(batch))
        {
            submitGpuSprite(*job);
            return;
        }
    }

    // claude-gsraster: fast path for 32-bit-layout frame/Z buffers (see
    // fastras::drawSpriteFast); PS2X_GS_FASTRAST=0 = this function as before.
    if (m_vram && fastras::formatsSupported(batch.state) && fastras::enabled())
    {
        const GSDrawState &fs = batch.state;
        const auto &ftex = fs.context.tex0;
        uint32_t *const paletteColors = t_paletteColors.data();
        uint64_t *const paletteValid = t_paletteValid.data();
        auto palette = [this, &fs, &ftex, paletteColors, paletteValid](uint8_t index) [[msvc::forceinline]] -> uint32_t
        {
            const uint64_t bit = 1ull << (index & 63u);
            uint64_t &valid = paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                paletteColors[index] = LookupCLUT(fs, index, ftex.cpsm, ftex.csm, ftex.csa, ftex.psm);
                valid |= bit;
            }
            return paletteColors[index];
        };
        auto genericSample = [this, &fs](float s, float t, float q, uint16_t u, uint16_t v) -> uint32_t
        {
            return SampleTexture(fs, s, t, q, u, v);
        };
        if (!t_textureCache && t_rowCount == 1u && fastras::drawSerialSpriteParallel(batch, m_vram, m_texturePageCache))
            return;
        fastras::drawSpriteFast(batch, m_vram, t_textureCache ? nullptr : &m_texturePageCache, palette, genericSample);
        return;
    }


    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;
    u32 z1 = static_cast<u32>(v1.z);

    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);

    const int unclippedX0 = x0;
    const int unclippedY0 = y0;
    const int spanX = std::max(1, x1 - x0);
    const int spanY = std::max(1, y1 - y0);
    const int unclippedX1 = unclippedX0 + spanX - 1;
    const int unclippedY1 = unclippedY0 + spanY - 1;

    // If the sprite rectangle is fully outside scissor, nothing should render.
    if (unclippedX1 < ctx.scissor.x0 || unclippedX0 > ctx.scissor.x1 ||
        unclippedY1 < ctx.scissor.y0 || unclippedY0 > ctx.scissor.y1)
        return;

    const int drawX0 = clampInt(unclippedX0, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY0 = clampInt(unclippedY0, ctx.scissor.y0, ctx.scissor.y1);
    const int drawX1 = clampInt(unclippedX1, ctx.scissor.x0, ctx.scissor.x1);
    const int drawY1 = clampInt(unclippedY1, ctx.scissor.y0, ctx.scissor.y1);

    const uint64_t alphaReg = ctx.alpha;
    const uint8_t alphaMode = static_cast<uint8_t>(alphaReg & 0xFFu);
    const uint8_t alphaFix = static_cast<uint8_t>((alphaReg >> 32) & 0xFFu);

    uint8_t r = v1.r, g = v1.g, b = v1.b, a = v1.a;

    if (state.prim.tme)
    {
        const auto &tex = ctx.tex0;
        const int texW = state.textureWidth;
        const int texH = state.textureHeight;

        float u0f, v0f, u1f, v1f;
        if (state.prim.fst)
        {
            u0f = static_cast<float>(v0.u >> 4);
            v0f = static_cast<float>(v0.v >> 4);
            u1f = static_cast<float>(v1.u >> 4);
            v1f = static_cast<float>(v1.v >> 4);
        }
        else
        {
            const float q0 = fabsQ(v0.q);
            const float q1 = fabsQ(v1.q);
            u0f = (v0.s / q0) * static_cast<float>(texW);
            v0f = (v0.t / q0) * static_cast<float>(texH);
            u1f = (v1.s / q1) * static_cast<float>(texW);
            v1f = (v1.t / q1) * static_cast<float>(texH);
        }

        float spriteW = static_cast<float>(spanX);
        float spriteH = static_cast<float>(spanY);
        if (spriteW < 1.0f)
            spriteW = 1.0f;
        if (spriteH < 1.0f)
            spriteH = 1.0f;

        for (int y = drawY0; y <= drawY1; ++y)
        {
            if (!rowIsMine(y))
                continue;
            float ty = (static_cast<float>(y - unclippedY0) + 0.5f) / spriteH;
            float texVf = v0f + (v1f - v0f) * ty;

            for (int x = drawX0; x <= drawX1; ++x)
            {
                float tx = (static_cast<float>(x - unclippedX0) + 0.5f) / spriteW;
                float texUf = u0f + (u1f - u0f) * tx;
                uint32_t texel = 0xFFFF00FFu;
                if (state.prim.fst)
                {
                    const int fixedU = static_cast<int>((texUf * 16.0f) + 0.5f);
                    const int fixedV = static_cast<int>((texVf * 16.0f) + 0.5f);
                    const uint16_t sampleU = static_cast<uint16_t>(clampInt(fixedU, 0, 0xFFFF));
                    const uint16_t sampleV = static_cast<uint16_t>(clampInt(fixedV, 0, 0xFFFF));
                    texel = SampleTexture(state, 0.0f, 0.0f, 1.0f, sampleU, sampleV);
                }
                else
                {
                    texel = SampleTexture(state, texUf / static_cast<float>(texW), texVf / static_cast<float>(texH), 1.0f, 0u, 0u);
                }

                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const TextureCombineResult color = combineTexture(tex, r, g, b, a, tr, tg, tb, ta);
                WritePixel(state, x, y, z1, color.r, color.g, color.b, color.a, v1.fog);
            }
        }
    }
    else
    {
        for (int y = drawY0; y <= drawY1; ++y)
        {
            if (!rowIsMine(y))
                continue;
            for (int x = drawX0; x <= drawX1; ++x)
                WritePixel(state, x, y, z1, r, g, b, a, v1.fog);
        }
    }
}

void GSCpuBackend::DrawTriangle(const GSPrimitiveBatch &batch)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const auto &ctx = state.context;
    static const bool earlyDepth = []
    {
        const char *value = std::getenv("PS2X_GS_EARLY_DEPTH");
        return !value || value[0] != '0';
    }();
    const bool depthTestEnabled = (ctx.test & (1ull << 16)) != 0u;
    const uint32_t ztestMethod = depthTestEnabled ? static_cast<uint32_t>((ctx.test >> 17) & 3u) : 1u;
    if (earlyDepth && ztestMethod == 0u)
        return;

    // claude-gsraster: fast path for 32-bit-layout frame/Z buffers (see
    // fastras::drawTriangleFast); PS2X_GS_FASTRAST=0 = this function as before.
    if (earlyDepth && m_vram && fastras::formatsSupported(state) && fastras::enabled())
    {
        const auto &tex = ctx.tex0;
        uint32_t *const paletteColors = t_paletteColors.data();
        uint64_t *const paletteValid = t_paletteValid.data();
        auto palette = [this, &state, &tex, paletteColors, paletteValid](uint8_t index) [[msvc::forceinline]] -> uint32_t
        {
            const uint64_t bit = 1ull << (index & 63u);
            uint64_t &valid = paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                paletteColors[index] = LookupCLUT(state, index, tex.cpsm, tex.csm, tex.csa, tex.psm);
                valid |= bit;
            }
            return paletteColors[index];
        };
        auto genericSample = [this, &state](float s, float t, float q, uint16_t u, uint16_t v) -> uint32_t
        {
            return SampleTexture(state, s, t, q, u, v);
        };
        // Parallel runs never sample pages written earlier in the run (the
        // frontend joins first), so their page cache always matches VRAM:
        // read VRAM directly. The serial path keeps its cache.
        fastras::drawTriangleFast(batch, m_vram, t_textureCache ? nullptr : &m_texturePageCache, palette, genericSample, earlyDepth);
        return;
    }
    const u32 zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    const u32 fbw = std::max<u32>(ctx.frame.fbw, 1u);

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    float fx0 = v0.x - static_cast<float>(ofx);
    float fy0 = v0.y - static_cast<float>(ofy);
    float fx1 = v1.x - static_cast<float>(ofx);
    float fy1 = v1.y - static_cast<float>(ofy);
    float fx2 = v2.x - static_cast<float>(ofx);
    float fy2 = v2.y - static_cast<float>(ofy);

    int minX = static_cast<int>(std::floor(std::min({fx0, fx1, fx2})));
    int maxX = static_cast<int>(std::ceil(std::max({fx0, fx1, fx2})));
    int minY = static_cast<int>(std::floor(std::min({fy0, fy1, fy2})));
    int maxY = static_cast<int>(std::ceil(std::max({fy0, fy1, fy2})));

    minX = clampInt(minX, ctx.scissor.x0, ctx.scissor.x1);
    maxX = clampInt(maxX, ctx.scissor.x0, ctx.scissor.x1);
    minY = clampInt(minY, ctx.scissor.y0, ctx.scissor.y1);
    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Speed: per row, narrow [minX, maxX] to the pixels whose barycentric
    // weights can pass the edge test. The weights are linear in x, so the span is
    // solved in double precision and then widened by a safety margin (in weight
    // space and in pixels); every pixel inside it still goes through the exact
    // per-pixel test below, so coverage is unchanged. Skips the empty corners of
    // the bounding box, which dominate for thin or diagonal triangles.
    // PS2X_RASTER_SPAN=0 disables it.
    static const bool s_rasterSpan = []
    {
        const char *v = std::getenv("PS2X_RASTER_SPAN");
        return !(v && v[0] == '0');
    }();
    const double spanScale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
    const double dw0dx = static_cast<double>(fy1 - fy2) * spanScale;
    const double dw1dx = static_cast<double>(fy2 - fy0) * spanScale;
    const double dw2dx = -dw0dx - dw1dx;

    for (int y = minY; y <= maxY; ++y)
    {
        if (!rowIsMine(y))
            continue;
        float py = static_cast<float>(y) + 0.5f;
        int rowMinX = minX;
        int rowMaxX = maxX;
        if (s_rasterSpan)
        {
            constexpr double kSpanWeightMargin = 1.0e-2;
            constexpr int kSpanPixelMargin = 2;
            const double pxStart = static_cast<double>(minX) + 0.5;
            const double dpy = static_cast<double>(py) - static_cast<double>(fy2);
            const double w0s = (static_cast<double>(fy1 - fy2) * (pxStart - fx2) + static_cast<double>(fx2 - fx1) * dpy) * spanScale;
            const double w1s = (static_cast<double>(fy2 - fy0) * (pxStart - fx2) + static_cast<double>(fx0 - fx2) * dpy) * spanScale;
            const double w2s = 1.0 - w0s - w1s;
            const double ws[3] = {w0s, w1s, w2s};
            const double dws[3] = {dw0dx, dw1dx, dw2dx};
            double lo = static_cast<double>(minX);
            double hi = static_cast<double>(maxX);
            bool empty = false;
            for (int e = 0; e < 3 && !empty; ++e)
            {
                const double limit = -static_cast<double>(kEdgeEpsilon) - kSpanWeightMargin;
                if (dws[e] == 0.0)
                {
                    if (ws[e] < limit)
                        empty = true;
                    continue;
                }
                // w(x) = ws + dws * (x - minX) >= limit
                const double xCross = static_cast<double>(minX) + (limit - ws[e]) / dws[e];
                if (dws[e] > 0.0)
                    lo = std::max(lo, std::floor(xCross) - kSpanPixelMargin);
                else
                    hi = std::min(hi, std::ceil(xCross) + kSpanPixelMargin);
            }
            if (empty || lo > hi)
                continue;
            rowMinX = static_cast<int>(lo);
            rowMaxX = static_cast<int>(hi);
        }
        for (int x = rowMinX; x <= rowMaxX; ++x)
        {
            float px = static_cast<float>(x) + 0.5f;

            float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
            float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
            float w2 = 1.0f - w0 - w1;

            if (w0 < -kEdgeEpsilon || w1 < -kEdgeEpsilon || w2 < -kEdgeEpsilon)
                continue;

            const uint32_t z = static_cast<uint32_t>(v0.z * w0 + v1.z * w1 + v2.z * w2 + 0.5);
            // Depth failure suppresses every write, including alpha-test fallback
            // writes. Reject covered fragments before texture sampling and blending.
            if (earlyDepth && ztestMethod >= 2u)
            {
                const uint32_t storedZ = ReadVramUnlocked(ctx.zbuf.psm, zbp, fbw, x, y);
                if (z < storedZ || (ztestMethod == 3u && z == storedZ))
                    continue;
            }

            uint8_t r, g, b, a;
            if (state.prim.iip)
            {
                r = clampU8(static_cast<int>(v0.r * w0 + v1.r * w1 + v2.r * w2));
                g = clampU8(static_cast<int>(v0.g * w0 + v1.g * w1 + v2.g * w2));
                b = clampU8(static_cast<int>(v0.b * w0 + v1.b * w1 + v2.b * w2));
                a = clampU8(static_cast<int>(v0.a * w0 + v1.a * w1 + v2.a * w2));
            }
            else
            {
                r = v2.r;
                g = v2.g;
                b = v2.b;
                a = v2.a;
            }

            if (state.prim.tme)
            {
                float is, it, iq;
                uint16_t iu, iv;
                if (state.prim.fst)
                {
                    iu = static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2);
                    iv = static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2);
                    is = 0.0f;
                    it = 0.0f;
                    iq = 1.0f;
                }
                else
                {
                    // The GS DDA interpolates the homogeneous S, T and Q
                    // values. Texel coordinates are calculated from S/Q and
                    // T/Q only after interpolation.
                    is = v0.s * w0 + v1.s * w1 + v2.s * w2;
                    it = v0.t * w0 + v1.t * w1 + v2.t * w2;
                    iq = v0.q * w0 + v1.q * w1 + v2.q * w2;
                    iu = 0;
                    iv = 0;
                }

                uint32_t texel = SampleTexture(state, is, it, iq, iu, iv);

                uint8_t tr = static_cast<uint8_t>(texel & 0xFF);
                uint8_t tg = static_cast<uint8_t>((texel >> 8) & 0xFF);
                uint8_t tb = static_cast<uint8_t>((texel >> 16) & 0xFF);
                uint8_t ta = static_cast<uint8_t>((texel >> 24) & 0xFF);

                const auto &tex = ctx.tex0;
                const uint8_t shadeR = r;
                const uint8_t shadeG = g;
                const uint8_t shadeB = b;
                const uint8_t shadeA = a;
                const TextureCombineResult color = combineTexture(tex, shadeR, shadeG, shadeB, shadeA, tr, tg, tb, ta);

                r = color.r;
                g = color.g;
                b = color.b;
                a = color.a;
            }

            const uint8_t fog = clampU8(static_cast<int>(v0.fog * w0 + v1.fog * w1 + v2.fog * w2));
            WritePixel(state, x, y, z, r, g, b, a, fog, earlyDepth);
        }
    }
}

void GSCpuBackend::DrawLine(const GSPrimitiveBatch &batch)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const auto &ctx = state.context;

    int ofx = ctx.xyoffset.ofx >> 4;
    int ofy = ctx.xyoffset.ofy >> 4;

    int x0 = static_cast<int>(v0.x) - ofx;
    int y0 = static_cast<int>(v0.y) - ofy;
    int x1 = static_cast<int>(v1.x) - ofx;
    int y1 = static_cast<int>(v1.y) - ofy;

    int dx = std::abs(x1 - x0);
    int dy = -std::abs(y1 - y0);
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    int totalSteps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
    if (totalSteps == 0)
        totalSteps = 1;
    int step = 0;

    for (;;)
    {
        float t = static_cast<float>(step) / static_cast<float>(totalSteps);
        uint8_t r, g, b, a;
        if (state.prim.iip)
        {
            r = clampU8(static_cast<int>(v0.r + (v1.r - v0.r) * t));
            g = clampU8(static_cast<int>(v0.g + (v1.g - v0.g) * t));
            b = clampU8(static_cast<int>(v0.b + (v1.b - v0.b) * t));
            a = clampU8(static_cast<int>(v0.a + (v1.a - v0.a) * t));
        }
        else
        {
            r = v1.r;
            g = v1.g;
            b = v1.b;
            a = v1.a;
        }

        double z = (v0.z + (v1.z - v0.z) * t);
        const uint8_t fog = clampU8(static_cast<int>(v0.fog + (v1.fog - v0.fog) * t));
        WritePixel(state, x0, y0, static_cast<u32>(z), r, g, b, a, fog);

        if (x0 == x1 && y0 == y1)
            break;

        int e2 = 2 * err;
        if (e2 >= dy)
        {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx)
        {
            err += dx;
            y0 += sy;
        }
        ++step;
    }
}

void GSCpuBackend::BeginTransfer(const GSTransferCommand &command)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_transfer = command;
    m_transferState.x = command.trxpos.dsax;
    m_transferState.y = command.trxpos.dsay;
    m_transferState.totalPixels = static_cast<uint32_t>(command.trxreg.rrw) * static_cast<uint32_t>(command.trxreg.rrh);
    m_transferState.copiedPixels = 0u;
    m_transferState.direction = command.direction;
    m_transferState.localToHostPendingBytes = 0u;

    if (command.direction == 2u)
        PerformLocalToLocalTransfer();
    else if (command.direction == 1u)
        PerformLocalToHostTransfer();
}

namespace
{
    // claude-gstitle: a few threads that write the rows of one large image upload in
    // parallel. The title screen uploads ~2.5 million palette-in-alpha pixels per frame
    // in five calls, all written by the GS thread while the draw helpers wait.
    // claude-t4upload: one row segment of a T8H (kKind 0), T4HL (1) or T4HH (2) upload: n pixels
    // from column x, input starting at a byte boundary (pixel 2i = low nibble of in[i] for T4).
    inline const bool g_uploadSimd = []
    {
        const char *v = std::getenv("PS2X_GS_UPLOAD_SIMD");
        const bool on = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-upload] T4HL/T4HH/T8H uploads 8 pixels at a time %s\n",
                     on ? "on" : "off (PS2X_GS_UPLOAD_SIMD=0)");
        return on;
    }();

    // The layout the 8-pixel groups rely on, checked once against the swizzle table.
    inline bool uploadGroupsOk()
    {
        static const bool ok = []
        {
            static constexpr uint32_t kCX[8] = {0u, 1u, 4u, 5u, 8u, 9u, 12u, 13u};
            for (uint32_t b = 0; b < 32u; ++b)
                for (uint32_t y = 0; y < 32u; ++y)
                    for (uint32_t x = 0; x < 64u; ++x)
                    {
                        const uint32_t base = fastras::g_pageC32[b][y][x & ~7u];
                        if (fastras::g_pageC32[b][y][x] != base + kCX[x & 7u] || (base & 63u) + 13u > 63u)
                        {
                            std::fprintf(stderr, "[gs-upload] unexpected PSMCT32 layout at b=%u y=%u x=%u: 8-pixel uploads off\n", b, y, x);
                            return false;
                        }
                    }
            return true;
        }();
        return ok;
    }

    template <int kKind>
    inline void uploadRowH(const fastras::Row32 &row, uint8_t *vram, uint32_t x, const uint8_t *in, uint32_t n)
    {
        constexpr uint32_t kMask32 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        constexpr uint32_t kMask8 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
        constexpr int kShift = kKind == 2 ? 4 : 0;
        constexpr uint8_t kKeep = static_cast<uint8_t>(~(0x0Fu << kShift));
        const auto scalarPixel = [&](uint32_t k) [[msvc::forceinline]]
        {
            uint8_t &b = vram[(row.pixel(x + k) * 4u + 3u) & kMask8];
            if constexpr (kKind == 0)
                b = in[k];
            else
            {
                const uint8_t packed = in[k >> 1];
                const uint8_t v = (k & 1u) != 0u ? static_cast<uint8_t>(packed >> 4u) : static_cast<uint8_t>(packed & 0x0Fu);
                b = static_cast<uint8_t>((b & kKeep) | (v << kShift));
            }
        };
        uint32_t i = 0;
        if (g_uploadSimd && uploadGroupsOk() && (kKind == 0 || (x & 1u) == 0u))
        {
            const uint32_t head = std::min(n, (8u - (x & 7u)) & 7u);
            for (; i < head; ++i)
                scalarPixel(i);
            const __m256i lanes = _mm256_setr_epi32(-1, -1, 0, 0, -1, -1, 0, 0);
            const __m256i keep = _mm256_set1_epi32(kKind == 0 ? 0x00FFFFFF : kKind == 1 ? static_cast<int>(0xF0FFFFFFu) : 0x0FFFFFFF);
            for (; i + 8u <= n; i += 8u)
            {
                uint8_t *const p = vram + ((row.pixel(x + i) * 4u) & kMask32);
                __m256i v0, v1;
                if constexpr (kKind == 0)
                {
                    const __m256i bytes = _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(in + i)));
                    v0 = _mm256_slli_epi32(_mm256_permutevar8x32_epi32(bytes, _mm256_setr_epi32(0, 1, 0, 0, 2, 3, 0, 0)), 24);
                    v1 = _mm256_slli_epi32(_mm256_permutevar8x32_epi32(bytes, _mm256_setr_epi32(4, 5, 0, 0, 6, 7, 0, 0)), 24);
                }
                else
                {
                    uint32_t packed;
                    std::memcpy(&packed, in + i / 2u, sizeof(packed));
                    const __m256i b = _mm256_set1_epi32(static_cast<int>(packed));
                    const __m256i nib = _mm256_set1_epi32(0x0F);
                    constexpr int kTop = kKind == 2 ? 28 : 24;
                    v0 = _mm256_slli_epi32(_mm256_and_si256(_mm256_srlv_epi32(b, _mm256_setr_epi32(0, 4, 0, 0, 8, 12, 0, 0)), nib), kTop);
                    v1 = _mm256_slli_epi32(_mm256_and_si256(_mm256_srlv_epi32(b, _mm256_setr_epi32(16, 20, 0, 0, 24, 28, 0, 0)), nib), kTop);
                }
                __m256i w0 = _mm256_maskload_epi32(reinterpret_cast<const int *>(p), lanes);
                __m256i w1 = _mm256_maskload_epi32(reinterpret_cast<const int *>(p + 32), lanes);
                w0 = _mm256_or_si256(_mm256_and_si256(w0, keep), v0);
                w1 = _mm256_or_si256(_mm256_and_si256(w1, keep), v1);
                _mm256_maskstore_epi32(reinterpret_cast<int *>(p), lanes, w0);
                _mm256_maskstore_epi32(reinterpret_cast<int *>(p + 32), lanes, w1);
            }
        }
        for (; i < n; ++i)
            scalarPixel(i);
    }

    class UploadPool
    {
    public:
        static UploadPool &get()
        {
            static UploadPool *pool = new UploadPool(); // never destroyed (threads are detached)
            return *pool;
        }
        unsigned threads() const { return m_threads; }
        // Runs fn(row) for row in [0, rows), rows split in chunks among the pool and the caller.
        template <class Fn>
        void run(uint32_t rows, Fn &&fn)
        {
            std::function<void(uint32_t)> job = std::forward<Fn>(fn);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_job = &job;
                m_rows = rows;
                m_next.store(0u, std::memory_order_relaxed);
                m_active = m_threads;
                ++m_generation;
            }
            m_cv.notify_all();
            work(job, rows);
            std::unique_lock<std::mutex> lock(m_mutex);
            m_doneCv.wait(lock, [this] { return m_active == 0u; });
            m_job = nullptr;
        }

    private:
        static constexpr uint32_t kChunk = 8u;
        UploadPool()
        {
            const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
            m_threads = std::min(7u, hw - 1u);
            for (unsigned i = 0; i < m_threads; ++i)
                std::thread([this] { loop(); }).detach();
        }
        void work(const std::function<void(uint32_t)> &job, uint32_t rows)
        {
            for (;;)
            {
                const uint32_t first = m_next.fetch_add(kChunk, std::memory_order_relaxed);
                if (first >= rows)
                    return;
                const uint32_t last = std::min(rows, first + kChunk);
                for (uint32_t r = first; r < last; ++r)
                    job(r);
            }
        }
        void loop()
        {
            uint64_t seen = 0;
            for (;;)
            {
                const std::function<void(uint32_t)> *job;
                uint32_t rows;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_cv.wait(lock, [&] { return m_generation != seen; });
                    seen = m_generation;
                    job = m_job;
                    rows = m_rows;
                }
                work(*job, rows);
                std::lock_guard<std::mutex> lock(m_mutex);
                if (--m_active == 0u)
                    m_doneCv.notify_all();
            }
        }
        std::mutex m_mutex;
        std::condition_variable m_cv, m_doneCv;
        const std::function<void(uint32_t)> *m_job = nullptr;
        uint32_t m_rows = 0;
        std::atomic<uint32_t> m_next{0};
        unsigned m_active = 0, m_threads = 0;
        uint64_t m_generation = 0;
    };
}

void GSCpuBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!data || sizeBytes == 0u || !m_vram || m_transferState.direction != 0u)
        return;
    if (m_transfer.trxreg.rrw == 0u || m_transfer.trxreg.rrh == 0u || m_transferState.totalPixels == 0u)
        return;

    const uint32_t dbp = m_transfer.bitbltbuf.dbp;
    const uint32_t dbw = std::max<uint32_t>(m_transfer.bitbltbuf.dbw, 1u);
    const uint8_t dpsm = m_transfer.bitbltbuf.dpsm;
    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t dsax = m_transfer.trxpos.dsax;
    const uint32_t rowEnd = dsax + rrw;
    uint32_t offset = 0u;

    auto advancePixel = [&](uint32_t count)
    {
        const uint32_t totalPixels = m_transferState.totalPixels;
        m_transferState.copiedPixels =
            std::min<uint32_t>(totalPixels, m_transferState.copiedPixels + count);

        if (m_transferState.copiedPixels >= totalPixels)
        {
            m_transferState.direction = 3u;
            m_transferState.totalPixels = 0u;
            return;
        }

        // The upload cursor advances at most two pixels at a time.
        m_transferState.x += count;
        while (m_transferState.x >= rowEnd)
        {
            m_transferState.x -= rrw;
            ++m_transferState.y;
        }
    };

    // claude-gsraster: the formats stored in 32-bit pages (CT32/24, Z32/24 and
    // the H palette formats) are written with the swizzle computed here instead
    // of through the per-pixel write function; T8H and CT32/Z32 rows are
    // copied a row segment at a time. Same bytes, same cursor updates.
    const fastras::PageTable32 *fastTable = nullptr;
    if (fastras::enabled())
    {
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_CT24:
        case GS_PSM_T8H:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
            fastTable = &fastras::g_pageC32;
            break;
        case GS_PSM_Z32:
        case GS_PSM_Z24:
            fastTable = &fastras::g_pageZ32;
            break;
        default:
            break;
        }
    }
    if (!fastTable)
    {
        // Unchanged path.
        while (offset < sizeBytes && m_transferState.direction == 0u)
        {
            switch (dpsm)
            {
            case GS_PSM_CT32:
            case GS_PSM_Z32:
            {
                if (sizeBytes - offset < 4u)
                    return;
                uint32_t value = 0u;
                std::memcpy(&value, data + offset, sizeof(value));
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 4u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_CT24:
            case GS_PSM_Z24:
            {
                if (sizeBytes - offset < 3u)
                    return;
                const uint32_t value = static_cast<uint32_t>(data[offset]) |
                                       (static_cast<uint32_t>(data[offset + 1u]) << 8u) |
                                       (static_cast<uint32_t>(data[offset + 2u]) << 16u);
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 3u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_CT16:
            case GS_PSM_CT16S:
            case GS_PSM_Z16:
            case GS_PSM_Z16S:
            {
                if (sizeBytes - offset < 2u)
                    return;
                uint16_t value = 0u;
                std::memcpy(&value, data + offset, sizeof(value));
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
                offset += 2u;
                advancePixel(1u);
                break;
            }
            case GS_PSM_T8:
            case GS_PSM_T8H:
                WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, data[offset++]);
                advancePixel(1u);
                break;
            case GS_PSM_T4:
            case GS_PSM_T4HL:
            case GS_PSM_T4HH:
            {
                const uint8_t packed = data[offset++];
                const uint32_t firstPixel = m_transferState.copiedPixels;
                const uint32_t x = m_transferState.x;
                const uint32_t y = m_transferState.y;
                WriteVramUnlocked(dpsm, dbp, dbw, x, y, packed & 0x0Fu);
                if (firstPixel + 1u < m_transferState.totalPixels)
                {
                    const bool wraps = x + 1u == rowEnd;
                    WriteVramUnlocked(dpsm, dbp, dbw, wraps ? dsax : x + 1u,
                                      y + static_cast<uint32_t>(wraps), packed >> 4u);
                }
                advancePixel(std::min<uint32_t>(2u, m_transferState.totalPixels - firstPixel));
                break;
            }
            default:
                return;
            }
        }
        return;
    }
    constexpr uint32_t kMask32 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
    constexpr uint32_t kMask8 = static_cast<uint32_t>(GSMem::MEMORY_SIZE - 1u);
    uint8_t *const vram = m_vram;
    auto writePixel = [&](uint32_t x, uint32_t y, uint32_t value) [[msvc::forceinline]]
    {
        if (!fastTable)
        {
            WriteVramUnlocked(dpsm, dbp, dbw, x, y, value);
            return;
        }
        const uint32_t pixel = fastras::row32(*fastTable, dbp, dbw, y).pixel(x);
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_Z32:
            fastras::store32(vram + ((pixel * 4u) & kMask32), value);
            break;
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            uint8_t *const p = vram + ((pixel * 4u) & kMask32);
            fastras::store32(p, (fastras::load32(p) & 0xFF000000u) | (value & 0x00FFFFFFu));
            break;
        }
        case GS_PSM_T8H:
            vram[(pixel * 4u + 3u) & kMask8] = static_cast<uint8_t>(value);
            break;
        case GS_PSM_T4HL:
        {
            uint8_t &b = vram[(pixel * 4u + 3u) & kMask8];
            b = static_cast<uint8_t>((b & ~0x0Fu) | (value & 0x0Fu));
            break;
        }
        case GS_PSM_T4HH:
        {
            uint8_t &b = vram[(pixel * 4u + 3u) & kMask8];
            b = static_cast<uint8_t>((b & ~(0x0Fu << 4u)) | ((value & 0x0Fu) << 4u));
            break;
        }
        default:
            break;
        }
    };
    // Pixels that can be written before the cursor wraps, short of the
    // transfer's last pixel (that one goes through the per-pixel path, so the
    // cursor ends exactly where it did before).
    auto segmentPixels = [&](uint32_t available) -> uint32_t
    {
        const uint32_t x = m_transferState.x;
        if (x >= rowEnd || m_transferState.copiedPixels + 1u >= m_transferState.totalPixels)
            return 0u;
        return std::min({rowEnd - x, m_transferState.totalPixels - m_transferState.copiedPixels - 1u, available});
    };

    // claude-gstitle: whole rows of a large T8H/T4HL/T4HH upload that starts at the row start
    // are written in parallel (each row touches only its own pixels). The transfer's last
    // pixel is left to the loop below, so the cursor ends exactly as before.
    if (fastras::titleFast() && (dpsm == GS_PSM_T8H || dpsm == GS_PSM_T4HL || dpsm == GS_PSM_T4HH) &&
        m_transferState.x == dsax && (dpsm == GS_PSM_T8H || (rrw % 2u) == 0u))
    {
        const uint32_t rowBytes = dpsm == GS_PSM_T8H ? rrw : rrw / 2u;
        const uint32_t pixelsLeft = m_transferState.totalPixels - m_transferState.copiedPixels;
        uint32_t rows = std::min(sizeBytes / rowBytes, pixelsLeft / rrw);
        if (rows != 0u && rows * rrw >= pixelsLeft)
            --rows; // keep the last pixel for the per-pixel path
        static const uint32_t s_parMin = []
        {
            const char *v = std::getenv("PS2X_GS_UPLOAD_PAR_MIN");
            const uint32_t n = v && *v ? static_cast<uint32_t>(std::strtoul(v, nullptr, 0)) : 16384u;
            std::fprintf(stderr, "[gs-upload] palette-format uploads of %u+ pixels written by several threads\n", n);
            return n;
        }();
        if (rows * rrw >= s_parMin && UploadPool::get().threads() != 0u)
        {
            const uint32_t y0 = m_transferState.y;
            const uint8_t *src = data + offset;
            const int shift = dpsm == GS_PSM_T4HH ? 4 : 0;
            const uint8_t keep = static_cast<uint8_t>(~(0x0Fu << shift));
            const uint8_t psmCopy = dpsm;
            UploadPool::get().run(rows, [&, psmCopy](uint32_t r)
            {
                const fastras::Row32 row = fastras::row32(fastras::g_pageC32, dbp, dbw, y0 + r);
                const uint8_t *in = src + static_cast<size_t>(r) * rowBytes;
                if (psmCopy == GS_PSM_T8H)
                    uploadRowH<0>(row, vram, dsax, in, rrw);
                else if (psmCopy == GS_PSM_T4HL)
                    uploadRowH<1>(row, vram, dsax, in, rrw);
                else
                    uploadRowH<2>(row, vram, dsax, in, rrw);
                (void)keep;
                (void)shift;
            });
            offset += rows * rowBytes;
            m_transferState.copiedPixels += rows * rrw;
            m_transferState.y += rows;
        }
    }

    while (offset < sizeBytes && m_transferState.direction == 0u)
    {
        switch (dpsm)
        {
        case GS_PSM_CT32:
        case GS_PSM_Z32:
        {
            if (sizeBytes - offset < 4u)
                return;
            if (fastTable)
            {
                const uint32_t n = segmentPixels((sizeBytes - offset) / 4u);
                if (n != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    const uint32_t x = m_transferState.x;
                    for (uint32_t i = 0; i < n; ++i)
                    {
                        uint32_t value;
                        std::memcpy(&value, data + offset + i * 4u, sizeof(value));
                        fastras::store32(vram + row.byteAddr(x + i), value);
                    }
                    offset += n * 4u;
                    advancePixel(n);
                    break;
                }
            }
            uint32_t value = 0u;
            std::memcpy(&value, data + offset, sizeof(value));
            writePixel(m_transferState.x, m_transferState.y, value);
            offset += 4u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_CT24:
        case GS_PSM_Z24:
        {
            if (sizeBytes - offset < 3u)
                return;
            const uint32_t value = static_cast<uint32_t>(data[offset]) |
                                   (static_cast<uint32_t>(data[offset + 1u]) << 8u) |
                                   (static_cast<uint32_t>(data[offset + 2u]) << 16u);
            writePixel(m_transferState.x, m_transferState.y, value);
            offset += 3u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
        {
            if (sizeBytes - offset < 2u)
                return;
            uint16_t value = 0u;
            std::memcpy(&value, data + offset, sizeof(value));
            WriteVramUnlocked(dpsm, dbp, dbw, m_transferState.x, m_transferState.y, value);
            offset += 2u;
            advancePixel(1u);
            break;
        }
        case GS_PSM_T8:
        case GS_PSM_T8H:
        {
            if (fastTable)
            {
                const uint32_t n = segmentPixels(sizeBytes - offset);
                if (n != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    uploadRowH<0>(row, vram, m_transferState.x, data + offset, n);
                    offset += n;
                    advancePixel(n);
                    break;
                }
            }
            writePixel(m_transferState.x, m_transferState.y, data[offset++]);
            advancePixel(1u);
            break;
        }
        case GS_PSM_T4:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
        {
            if (dpsm != GS_PSM_T4)
            {
                // Whole bytes (two pixels each) that stay on this row.
                const uint32_t k = std::min(segmentPixels(2u * (sizeBytes - offset)) / 2u, sizeBytes - offset);
                if (k != 0u)
                {
                    const fastras::Row32 row = fastras::row32(*fastTable, dbp, dbw, m_transferState.y);
                    if (dpsm == GS_PSM_T4HH)
                        uploadRowH<2>(row, vram, m_transferState.x, data + offset, 2u * k);
                    else
                        uploadRowH<1>(row, vram, m_transferState.x, data + offset, 2u * k);
                    offset += k;
                    advancePixel(2u * k);
                    break;
                }
            }
            const uint8_t packed = data[offset++];
            const uint32_t firstPixel = m_transferState.copiedPixels;
            const uint32_t x = m_transferState.x;
            const uint32_t y = m_transferState.y;
            writePixel(x, y, packed & 0x0Fu);
            if (firstPixel + 1u < m_transferState.totalPixels)
            {
                const bool wraps = x + 1u == rowEnd;
                writePixel(wraps ? dsax : x + 1u,
                           y + static_cast<uint32_t>(wraps), packed >> 4u);
            }
            advancePixel(std::min<uint32_t>(2u, m_transferState.totalPixels - firstPixel));
            break;
        }
        default:
            return;
        }
    }
}

void GSCpuBackend::PerformLocalToLocalTransfer()
{
    if (!m_vram)
        return;

    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t rrh = m_transfer.trxreg.rrh;
    const uint32_t total = rrw * rrh;
    if (total == 0u)
    {
        m_transferState.direction = 3u;
        return;
    }

    for (uint32_t pixel = 0; pixel < total; ++pixel)
    {
        uint32_t x = pixel % rrw;
        uint32_t y = pixel / rrw;
        if ((m_transfer.trxpos.dir & 0x2u) != 0u)
            x = rrw - x - 1u;
        if ((m_transfer.trxpos.dir & 0x1u) != 0u)
            y = rrh - y - 1u;

        const uint32_t value = ReadVramUnlocked(m_transfer.bitbltbuf.spsm,
                                                m_transfer.bitbltbuf.sbp,
                                                std::max<uint32_t>(m_transfer.bitbltbuf.sbw, 1u),
                                                x + m_transfer.trxpos.ssax,
                                                y + m_transfer.trxpos.ssay);
        WriteVramUnlocked(m_transfer.bitbltbuf.dpsm,
                          m_transfer.bitbltbuf.dbp,
                          std::max<uint32_t>(m_transfer.bitbltbuf.dbw, 1u),
                          x + m_transfer.trxpos.dsax,
                          y + m_transfer.trxpos.dsay,
                          value);
    }

    m_transferState.copiedPixels = total;
    m_transferState.direction = 3u;
}

void GSCpuBackend::PerformLocalToHostTransfer()
{
    m_localToHostBuffer.clear();
    m_localToHostReadPos = 0u;
    if (!m_vram)
        return;

    const uint32_t rrw = m_transfer.trxreg.rrw;
    const uint32_t rrh = m_transfer.trxreg.rrh;
    const uint32_t sbw = std::max<uint32_t>(m_transfer.bitbltbuf.sbw, 1u);
    const uint8_t spsm = m_transfer.bitbltbuf.spsm;
    const uint32_t bpp = static_cast<uint32_t>(GSMem::BitsPerPixel(static_cast<GSMem::PixelStorageMode>(spsm)));
    const uint32_t total = rrw * rrh;
    m_localToHostBuffer.reserve((static_cast<size_t>(total) * bpp + 7u) / 8u);

    for (uint32_t pixel = 0u; pixel < total; ++pixel)
    {
        const uint32_t x = pixel % rrw;
        const uint32_t y = pixel / rrw;
        const uint32_t value = ReadVramUnlocked(spsm,
                                                m_transfer.bitbltbuf.sbp,
                                                sbw,
                                                x + m_transfer.trxpos.ssax,
                                                y + m_transfer.trxpos.ssay);
        switch (bpp)
        {
        case 32:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 16u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 24u));
            break;
        case 24:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 16u));
            break;
        case 16:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value >> 8u));
            break;
        case 8:
            m_localToHostBuffer.push_back(static_cast<uint8_t>(value));
            break;
        case 4:
        {
            if ((pixel & 1u) != 0u)
                break;
            uint32_t next = 0u;
            if (pixel + 1u < total)
            {
                const uint32_t nextPixel = pixel + 1u;
                const uint32_t nextX = nextPixel % rrw;
                const uint32_t nextY = nextPixel / rrw;
                next = ReadVramUnlocked(spsm, m_transfer.bitbltbuf.sbp, sbw,
                                        nextX + m_transfer.trxpos.ssax,
                                        nextY + m_transfer.trxpos.ssay);
            }
            m_localToHostBuffer.push_back(static_cast<uint8_t>((value & 0x0Fu) | ((next & 0x0Fu) << 4u)));
            break;
        }
        default:
            break;
        }
    }

    m_transferState.copiedPixels = total;
    m_transferState.localToHostPendingBytes = m_localToHostBuffer.size();
}

uint32_t GSCpuBackend::ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!dst || maxBytes == 0u || m_localToHostReadPos >= m_localToHostBuffer.size())
        return 0u;
    const size_t count = std::min<size_t>(maxBytes, m_localToHostBuffer.size() - m_localToHostReadPos);
    std::memcpy(dst, m_localToHostBuffer.data() + m_localToHostReadPos, count);
    m_localToHostReadPos += count;
    m_transferState.localToHostPendingBytes = m_localToHostBuffer.size() - m_localToHostReadPos;
    return static_cast<uint32_t>(count);
}

bool GSCpuBackend::ClearFramebuffer(const GSContext &context, uint32_t rgba)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_vram || context.frame.fbw == 0u)
        return false;

    const uint32_t x0 = context.scissor.x0;
    const uint32_t x1 = std::max<uint32_t>(x0, context.scissor.x1);
    const uint32_t y0 = context.scissor.y0;
    const uint32_t y1 = std::max<uint32_t>(y0, context.scissor.y1);
    uint8_t r = static_cast<uint8_t>(rgba);
    uint8_t g = static_cast<uint8_t>(rgba >> 8u);
    uint8_t b = static_cast<uint8_t>(rgba >> 16u);
    uint8_t a = static_cast<uint8_t>(rgba >> 24u);
    if ((context.fba & 1ull) != 0ull && context.frame.psm != GS_PSM_CT24)
        a |= 0x80u;

    const uint32_t fbp = GSInternal::framePageBaseToBlock(context.frame.fbp);
    const uint32_t fbw = std::max<uint32_t>(context.frame.fbw, 1u);
    if (context.frame.psm == GS_PSM_CT32 || context.frame.psm == GS_PSM_CT24)
    {
        const uint32_t source = static_cast<uint32_t>(r) |
                                (static_cast<uint32_t>(g) << 8u) |
                                (static_cast<uint32_t>(b) << 16u) |
                                (static_cast<uint32_t>(a) << 24u);
        for (uint32_t y = y0; y <= y1; ++y)
            for (uint32_t x = x0; x <= x1; ++x)
            {
                uint32_t pixel = source;
                if (context.frame.fbmsk != 0u)
                {
                    const uint32_t old = ReadVramUnlocked(context.frame.psm, fbp, fbw, x, y);
                    pixel = (pixel & ~context.frame.fbmsk) | (old & context.frame.fbmsk);
                }
                WriteVramUnlocked(context.frame.psm, fbp, fbw, x, y, pixel);
            }
        return true;
    }

    if (context.frame.psm == GS_PSM_CT16 || context.frame.psm == GS_PSM_CT16S)
    {
        const uint16_t source = encodeFramePixelPSMCT16(r, g, b, a);
        const uint16_t mask = static_cast<uint16_t>(context.frame.fbmsk);
        for (uint32_t y = y0; y <= y1; ++y)
            for (uint32_t x = x0; x <= x1; ++x)
            {
                uint16_t pixel = source;
                if (mask != 0u)
                {
                    const uint16_t old = static_cast<uint16_t>(ReadVramUnlocked(context.frame.psm, fbp, fbw, x, y));
                    pixel = static_cast<uint16_t>((pixel & ~mask) | (old & mask));
                }
                WriteVramUnlocked(context.frame.psm, fbp, fbw, x, y, pixel);
            }
        return true;
    }
    return false;
}

bool GSCpuBackend::CopyFrameToHostRgba(const GSFrameReg &frame,
                                       uint32_t width,
                                       uint32_t height,
                                       std::vector<uint8_t> &outPixels,
                                       bool preserveAlpha,
                                       bool useLocalMemoryLayout,
                                       bool frameBaseIsPages,
                                       uint32_t sourceOriginX,
                                       uint32_t sourceOriginY) const
{
    if (!m_vram || m_vramSize == 0u)
        return false;

    outPixels.assign(kHostFrameWidth * kHostFrameHeight * 4u, 0u);
    const uint32_t baseBytes = frameBaseIsPages ? frame.fbp * 8192u : frame.fbp * 256u;
    const uint32_t basePtr = frameBaseIsPages ? GSInternal::framePageBaseToBlock(frame.fbp) : frame.fbp;
    const uint32_t fbw = frame.fbw ? frame.fbw : kHostFrameWidth / 64u;
    const uint32_t bytesPerPixel = (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S) ? 2u : 4u;
    const uint32_t stride = fbw * 64u * bytesPerPixel;

    for (uint32_t y = 0; y < height; ++y)
    {
        uint8_t *dst = outPixels.data() + y * kHostFrameWidth * 4u;
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t sx = sourceOriginX + x;
            const uint32_t sy = sourceOriginY + y;
            if (frame.psm == GS_PSM_CT32 || frame.psm == GS_PSM_CT24)
            {
                uint32_t color = 0u;
                if (useLocalMemoryLayout)
                    color = ReadVramUnlocked(frame.psm, basePtr, fbw, sx, sy);
                else
                {
                    const uint32_t pixelBytes = frame.psm == GS_PSM_CT24 ? 3u : 4u;
                    const uint64_t offset = static_cast<uint64_t>(baseBytes) + static_cast<uint64_t>(sy) * stride + static_cast<uint64_t>(sx) * pixelBytes;
                    if (offset + pixelBytes > m_vramSize)
                        return false;
                    color = m_vram[offset] | (static_cast<uint32_t>(m_vram[offset + 1u]) << 8u) |
                            (static_cast<uint32_t>(m_vram[offset + 2u]) << 16u);
                    if (pixelBytes == 4u)
                        color |= static_cast<uint32_t>(m_vram[offset + 3u]) << 24u;
                }
                dst[x * 4u] = static_cast<uint8_t>(color);
                dst[x * 4u + 1u] = static_cast<uint8_t>(color >> 8u);
                dst[x * 4u + 2u] = static_cast<uint8_t>(color >> 16u);
                dst[x * 4u + 3u] = preserveAlpha && frame.psm != GS_PSM_CT24 ? static_cast<uint8_t>(color >> 24u) : 255u;
            }
            else if (frame.psm == GS_PSM_CT16 || frame.psm == GS_PSM_CT16S)
            {
                uint16_t color = 0u;
                if (useLocalMemoryLayout)
                    color = static_cast<uint16_t>(ReadVramUnlocked(frame.psm, basePtr, fbw, sx, sy));
                else
                {
                    const uint64_t offset = static_cast<uint64_t>(baseBytes) + static_cast<uint64_t>(sy) * stride + static_cast<uint64_t>(sx) * 2u;
                    if (offset + 2u > m_vramSize)
                        return false;
                    std::memcpy(&color, m_vram + offset, sizeof(color));
                }
                const uint32_t r = color & 31u;
                const uint32_t g = (color >> 5u) & 31u;
                const uint32_t b = (color >> 10u) & 31u;
                dst[x * 4u] = static_cast<uint8_t>((r << 3u) | (r >> 2u));
                dst[x * 4u + 1u] = static_cast<uint8_t>((g << 3u) | (g >> 2u));
                dst[x * 4u + 2u] = static_cast<uint8_t>((b << 3u) | (b >> 2u));
                dst[x * 4u + 3u] = preserveAlpha ? ((color & 0x8000u) ? 0x80u : 0u) : 255u;
            }
            else
            {
                outPixels.clear();
                return false;
            }
        }
    }
    return true;
}

PresentationFrame GSCpuBackend::Present(const GSPresentationRequest &request)
{
    // Snapshot local memory under the backend lock, then perform the expensive
    // display conversion without holding the producer-side raster lock.
    thread_local std::vector<uint8_t> snapshot;
    GSPresentationRequest consistent = request;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_vram || m_vramSize == 0u)
            return {};
        if (consistent.refreshUnderLock)
            consistent.refreshUnderLock(consistent.refreshUser, consistent);
        snapshot.resize(m_vramSize);
        std::memcpy(snapshot.data(), m_vram, m_vramSize);
    }

    thread_local GSCpuBackend snapshotBackend;
    snapshotBackend.Initialize(snapshot.data(), static_cast<uint32_t>(snapshot.size()));
    return snapshotBackend.PresentFromLocalMemory(consistent);
}

PresentationFrame GSCpuBackend::PresentFromLocalMemory(const GSPresentationRequest &request)
{
    PresentationFrame result{};
    const GSPmodeState pmode = decodePmode(request.pmode);
    const GSSmode2State smode2 = decodeSMode2(request.smode2);
    const bool fieldMode = smode2.interlaced && !smode2.frameMode;
    const bool oddField = (request.vsyncTick & 1ull) != 0ull;
    const GSFrameReg displayFrame1 = decodeDisplayFrame(request.dispfb1);
    const GSFrameReg displayFrame2 = decodeDisplayFrame(request.dispfb2);
    const GSDisplayReadOrigin origin1 = decodeDisplayReadOrigin(request.dispfb1);
    const GSDisplayReadOrigin origin2 = decodeDisplayReadOrigin(request.dispfb2);
    uint32_t width1 = 0u, height1 = 0u, width2 = 0u, height2 = 0u;
    decodeDisplaySize(request.display1, width1, height1);
    decodeDisplaySize(request.display2, width2, height2);
    const bool valid1 = pmode.enableCrt1 && hasDisplaySetup(request.display1, displayFrame1);
    const bool valid2 = pmode.enableCrt2 && hasDisplaySetup(request.display2, displayFrame2);
    if (!valid1 && !valid2)
        return result;

    auto copySource = [&](const GSFrameReg &displayFrame,
                          const GSDisplayReadOrigin &origin,
                          uint32_t width,
                          uint32_t height,
                          bool allowPreferred,
                          bool preserveAlpha,
                          GSFrameReg &selected,
                          std::vector<uint8_t> &pixels,
                          bool &usedPreferred) -> bool
    {
        selected = displayFrame;
        pixels.clear();
        usedPreferred = false;
        if (allowPreferred && request.hasPreferredSource && request.preferredDestFbp == displayFrame.fbp &&
            (request.preferredSource.fbw != 0u || request.preferredSource.fbp != displayFrame.fbp) &&
            CopyFrameToHostRgba(request.preferredSource, width, height, pixels, preserveAlpha, true, false, 0u, 0u))
        {
            selected = request.preferredSource;
            usedPreferred = true;
        }
        if (pixels.empty() && !CopyFrameToHostRgba(displayFrame, width, height, pixels, preserveAlpha, true, true, origin.x, origin.y))
            return false;

        // Upstream heuristic: when the displayed buffer is entirely black, show another context's
        // frame instead. On a PS2 a black frame is simply black; during fades this showed the
        // half-drawn back buffer and made the screen flicker (Shadow Hearts boot -> MIDWAY logo).
        // Off by default; PS2X_BLACK_FALLBACK=1 restores it.
        static const bool blackFallback = []
        {
            const char *v = std::getenv("PS2X_BLACK_FALLBACK");
            return v != nullptr && v[0] == '1';
        }();
        if (blackFallback && !usedPreferred && displayFrame.fbp == 0u && countNonBlackPixels(pixels, width, height) == 0u)
        {
            for (const GSFrameReg &candidate : request.contextFrames)
            {
                if (candidate.fbp == selected.fbp && candidate.fbw == selected.fbw && candidate.psm == selected.psm)
                    continue;
                std::vector<uint8_t> candidatePixels;
                if (!CopyFrameToHostRgba(candidate, width, height, candidatePixels, preserveAlpha, true, true, 0u, 0u))
                    continue;
                if (countNonBlackPixels(candidatePixels, width, height) == 0u)
                    continue;
                selected = candidate;
                pixels.swap(candidatePixels);
                break;
            }
        }
        return true;
    };

    if (valid1 && valid2)
    {
        GSFrameReg selected1{}, selected2{};
        std::vector<uint8_t> crt1, crt2;
        bool preferred1 = false, preferred2 = false;
        if (copySource(displayFrame1, origin1, width1, height1, false, true, selected1, crt1, preferred1) &&
            copySource(displayFrame2, origin2, width2, height2, false, true, selected2, crt2, preferred2))
        {
            result.width = std::max(width1, width2);
            result.height = std::max(height1, height2);
            result.pixels.assign(kHostFrameWidth * kHostFrameHeight * 4u, 0u);
            const uint8_t bgR = static_cast<uint8_t>(request.bgcolor);
            const uint8_t bgG = static_cast<uint8_t>(request.bgcolor >> 8u);
            const uint8_t bgB = static_cast<uint8_t>(request.bgcolor >> 16u);
            for (uint32_t y = 0; y < result.height; ++y)
                for (uint32_t x = 0; x < result.width; ++x)
                {
                    uint8_t *dst = result.pixels.data() + (y * kHostFrameWidth + x) * 4u;
                    dst[0] = bgR;
                    dst[1] = bgG;
                    dst[2] = bgB;
                    dst[3] = pmode.alp;
                }
            if (!pmode.slbg)
                for (uint32_t y = 0; y < height2; ++y)
                    std::memcpy(result.pixels.data() + y * kHostFrameWidth * 4u, crt2.data() + y * kHostFrameWidth * 4u, width2 * 4u);
            for (uint32_t y = 0; y < height1; ++y)
                for (uint32_t x = 0; x < width1; ++x)
                {
                    const uint8_t *src = crt1.data() + (y * kHostFrameWidth + x) * 4u;
                    uint8_t *dst = result.pixels.data() + (y * kHostFrameWidth + x) * 4u;
                    const uint32_t factor = pmode.mmod ? pmode.alp : std::min<uint32_t>(255u, static_cast<uint32_t>(src[3]) * 2u);
                    dst[0] = blendPresentationChannel(src[0], dst[0], factor);
                    dst[1] = blendPresentationChannel(src[1], dst[1], factor);
                    dst[2] = blendPresentationChannel(src[2], dst[2], factor);
                    dst[3] = pmode.amod ? dst[3] : src[3];
                }
            normalizePresentationAlpha(result.pixels, result.width, result.height);
            if (fieldMode)
                applyFieldPresentation(result.pixels, result.width, result.height, oddField);
            result.displayFbp = displayFrame1.fbp;
            result.sourceFbp = selected1.fbp;
            return result;
        }
    }

    const GSFrameReg &displayFrame = valid1 ? displayFrame1 : displayFrame2;
    const GSDisplayReadOrigin &origin = valid1 ? origin1 : origin2;
    result.width = valid1 ? width1 : width2;
    result.height = valid1 ? height1 : height2;
    GSFrameReg selected = displayFrame;
    if (!copySource(displayFrame, origin, result.width, result.height, true, false, selected, result.pixels, result.usedPreferred))
        return {};
    if (fieldMode)
        applyFieldPresentation(result.pixels, result.width, result.height, oddField);
    normalizePresentationAlpha(result.pixels, result.width, result.height);
    result.displayFbp = displayFrame.fbp;
    result.sourceFbp = selected.fbp;
    return result;
}

// claude-gsraster: PS2X_GS_GPU_MIN_PIXELS=N leaves sprites smaller than N pixels
// to the CPU rasteriser (same pixels either way); default 0 = as before.
std::optional<SpriteDraw> prepareGpuSprite(const GSPrimitiveBatch& batch)
{
    static const uint64_t minPixels = []
    {
        const char *v = std::getenv("PS2X_GS_GPU_MIN_PIXELS");
        return v ? std::strtoull(v, nullptr, 0) : 65536ull; // claude-gsbattle: was 0
    }();
    std::optional<SpriteDraw> job = prepareGpuSpriteAll(batch);
    if (job && minPixels != 0u && static_cast<uint64_t>(job->params.width) * job->params.height < minPixels)
        return std::nullopt;
    return job;
}
