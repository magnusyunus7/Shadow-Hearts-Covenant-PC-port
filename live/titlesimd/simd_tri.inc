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
