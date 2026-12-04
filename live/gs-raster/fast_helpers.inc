
// claude-gsraster: direct swizzle addressing for the fast triangle path.
// Same page tables as ps2_gs_memory.cpp (32-bit colour and Z layouts), built
// here so the rasteriser can compute an address once per pixel and reuse it
// for the read and the write, instead of going through a function pointer and
// a format switch for every access. PS2X_GS_FASTRAST=0 turns the fast paths off.
namespace fastras
{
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
        uint32_t pixel(uint32_t x) const
        {
            return (pageRow + x / 64u) * 2048u + table[x % 64u];
        }
        // Byte address of a 32-bit pixel (masked like PixelStorageTraits::Read/Write).
        uint32_t byteAddr(uint32_t x) const
        {
            return (pixel(x) * 4u) & static_cast<uint32_t>(GSMem::MEMORY_SIZE - 4u);
        }
    };

    inline Row32 row32(const PageTable32 &table, uint32_t block, uint32_t bw, uint32_t y)
    {
        return {&table[block % 32u][y % 32u][0], block / 32u + (y / 32u) * bw};
    }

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
    // frame/Z formats and texture kind (0 none, 1 SampleTexture, 2 T8H, 3 CT32, 4 CT24).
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
