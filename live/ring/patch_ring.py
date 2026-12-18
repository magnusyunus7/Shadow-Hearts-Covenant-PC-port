# patch_ring.py (claude-boss): a faster row for big bilinear T4HL/T4HH triangles blended on a CT24 frame (the glow
# rings of the lightning moves: a 64x64 texture over most of the screen, dozens of layers a frame).
# Same pixels as drawTriangleSimd's general row; PS2X_GS_RING=0 = as before.
from pathlib import Path
p = Path('GS_CPU_BACKEND.cpp'); t = p.read_text()
def rep(old, new):
    global t
    assert t.count(old) == 1, (t.count(old), old[:80])
    t = t.replace(old, new)

rep('''    template <bool kFb24, bool kZ24, int kTex, class Palette>
    __declspec(noinline) bool drawTriangleSimd(''', '''    // claude-ring: see the row in drawTriangleSimd. codes: one byte per bilinear cell (palette index of the left
    // texel, of the right one << 4), rows 2*width apart, column 0 = the cell left of the texture (CLAMP).
    // pairs: for each byte, the left colour and right minus left, as floats.
    inline bool ringTri()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GS_RING");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-ring] big blended 4-bit-texture triangles %s\\n", enabled ? "unpack the texture once" : "as before (PS2X_GS_RING=0)");
            return enabled;
        }();
        return on;
    }
    struct RingScratch
    {
        alignas(64) uint8_t codes[2 * 128 * 128 + 64];
        alignas(32) float pairs[256][8];
        uint32_t pal[16];
        bool palSet = false;
    };
    inline RingScratch &ringScratch()
    {
        static thread_local std::unique_ptr<RingScratch> s;
        if (!s)
            s = std::make_unique<RingScratch>();
        return *s;
    }

    template <bool kFb24, bool kZ24, int kTex, class Palette>
    __declspec(noinline) bool drawTriangleSimd(''')

rep('''        constexpr float kEdgeEpsilon = 1.0e-4f;
        for (int y = nextMyRow(su.minY); y <= su.maxY; y = nextMyRow(y + 1))
        {
            
''', '''        // claude-ring: which triangles take the faster row, and their unpacked texture.
        constexpr bool kRing = kFb24 && (kTex == 5 || kTex == 6);
        bool ring = false, ringZWrite = false;
        const RingScratch *rs = nullptr;
        __m128i ringShift = _mm_setzero_si128();
        if constexpr (kRing)
        {
            const bool allPass = !ate || atst == 1u;
            const bool colourOnly = ate && atst == 0u && (afail == 1u || afail == 3u);
            const int cw = std::min(su.maxX, sx1) - std::max(su.minX, sx0) + 1, ch = std::min(su.maxY, sy1) - std::max(su.minY, sy0) + 1;
            const float rows = static_cast<float>(t_rowCount > 1u ? t_rowCount : 1u);
            if (linear && tfx == 0u && abe && !pabe && !fge && fbmsk == 0u && (allPass || colourOnly) && wrapU < 2u && wrapV < 2u &&
                cw > 0 && ch > 0 && texW >= 8 && texW * texH <= 128 * 128 && (texW & (texW - 1)) == 0 && ringTri() &&
                std::min(su.absDenom * 0.5f, static_cast<float>(cw) * static_cast<float>(ch)) >= static_cast<float>(texW * texH) * 0.25f * rows)
            {
                RingScratch &s = ringScratch();
                for (int v = 0; v < texH; ++v)
                {
                    const uint32_t vv = static_cast<uint32_t>(v);
                    const uint32_t odd = vv & 1u;
                    const uint32_t row = ((tbp >> 5) + (vv >> 5) * tbw) * 2048u + (tbp & 31u) * 64u +
                                         static_cast<uint32_t>(kSwzCY[vv & 7u] + kSwzBY[(vv >> 3) & 3u]) - odd * 2u;
                    uint8_t *const out = s.codes + static_cast<size_t>(v) * 2u * static_cast<size_t>(texW);
                    for (uint32_t u = 0; u < static_cast<uint32_t>(texW); u += 8u)
                    {
                        const uint32_t at = ((row + (u >> 6) * 2048u + static_cast<uint32_t>(kSwzBX[(u >> 3) & 7u])) * 4u) & (GSMem::MEMORY_SIZE - 4u);
                        const __m256i lo = _mm256_load_si256(reinterpret_cast<const __m256i *>(vram + at));
                        const __m256i hi = _mm256_load_si256(reinterpret_cast<const __m256i *>(vram + at + 32u));
                        __m256i n = odd ? _mm256_unpackhi_epi64(lo, hi) : _mm256_unpacklo_epi64(lo, hi); // 0 1 4 5 | 2 3 6 7
                        n = kTex == 5 ? _mm256_srli_epi32(n, 28) : _mm256_and_si256(_mm256_srli_epi32(n, 24), _mm256_set1_epi32(15));
                        n = _mm256_permute4x64_epi64(n, 0xD8);
                        const __m128i w = _mm_packs_epi32(_mm256_castsi256_si128(n), _mm256_extracti128_si256(n, 1));
                        _mm_storel_epi64(reinterpret_cast<__m128i *>(out + 1u + u), _mm_packus_epi16(w, w));
                    }
                    // Indices -> cells. Column 0 is left of the texture: both its texels are the first one (CLAMP only).
                    const uint8_t first = out[1], last = wrapU == 0u ? out[1] : out[texW];
                    for (int u = 1; u < texW; u += 8)
                    {
                        const __m128i a = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(out + u));
                        const __m128i b = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(out + u + 1));
                        _mm_storel_epi64(reinterpret_cast<__m128i *>(out + u), _mm_or_si128(a, _mm_slli_epi16(b, 4)));
                    }
                    out[texW] = static_cast<uint8_t>((out[texW] & 15u) | (last << 4));
                    out[0] = static_cast<uint8_t>(first | (first << 4));
                }
                if (!s.palSet || std::memcmp(s.pal, palTab, sizeof(s.pal)) != 0)
                {
                    std::memcpy(s.pal, palTab, sizeof(s.pal));
                    s.palSet = true;
                    __m128 c[16];
                    for (int i = 0; i < 16; ++i)
                        c[i] = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(static_cast<int>(s.pal[i]))));
                    for (int i = 0; i < 256; ++i)
                    {
                        _mm_store_ps(s.pairs[i], c[i & 15]);
                        _mm_store_ps(s.pairs[i] + 4, _mm_sub_ps(c[i >> 4], c[i & 15]));
                    }
                }
                ring = true;
                if (g_simdStats)
                {
                    static std::atomic<uint64_t> s_rings{0};
                    const uint64_t n = s_rings.fetch_add(1u, std::memory_order_relaxed) + 1u;
                    if ((n & (n - 1u)) == 0u)
                        std::fprintf(stderr, "[gs-ring] %llu triangles\\n", static_cast<unsigned long long>(n));
                }
                ringZWrite = depthWrite && allPass;
                ringShift = _mm_cvtsi32_si128(static_cast<int>(_tzcnt_u32(static_cast<uint32_t>(texW))) + 1);
                rs = &s;
            }
        }
        // One row of such a triangle, x in groups of 8 aligned pixels: those lie in one 64-byte column of the frame
        // (and of Z), as pairs 0 1 . . | 2 3 . . and 4 5 . . | 6 7 . ., the other row of the column in between.
        auto ringRow = [&](auto oddTag, int y, int xBegin, int xEnd, __m256 vb0, __m256 vb1, uint32_t fbBase, uint32_t zBase) [[msvc::forceinline]]
        {
            constexpr bool kOdd = decltype(oddTag)::value;
            const __m256i vxLast = _mm256_set1_epi32(xEnd + 1), vxFirst = _mm256_set1_epi32(xBegin - 1);
            const __m256i zero = _mm256_setzero_si256();
            const __m256i c255 = _mm256_set1_epi16(255);
            const __m256i flat = _mm256_set1_epi64x(static_cast<long long>(static_cast<uint64_t>(v2.r) | (static_cast<uint64_t>(v2.g) << 16) |
                                                                           (static_cast<uint64_t>(v2.b) << 32) | (static_cast<uint64_t>(v2.a) << 48)));
            const __m256i alphaOf = _mm256_setr_epi8(6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15, 6, 7, 6, 7, 6, 7, 6, 7, 14, 15, 14, 15, 14, 15, 14, 15);
            const __m256i fixed = _mm256_set1_epi16(static_cast<short>((csel == 1u ? 0x80u : static_cast<uint32_t>((alphaReg >> 32) & 0xFFu)) << 3));
            const __m256 v05 = _mm256_set1_ps(0.5f);
            const __m256i vTop = _mm256_set1_epi32(texW - 1), vLeft = _mm256_set1_epi32(-1);
            const uint8_t *const codes = rs->codes;
            const float(*const pairs)[8] = rs->pairs;
            for (int x = xBegin & ~7; x <= xEnd; x += 8)
            {
                const __m256i xi = _mm256_add_epi32(_mm256_set1_epi32(x), iota);
                const __m256 dx = _mm256_sub_ps(_mm256_add_ps(_mm256_cvtepi32_ps(xi), half), vfx2);
                const __m256 w0 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a0, dx), vb0), wind), inv);
                const __m256 w1 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a1, dx), vb1), wind), inv);
                const __m256 w2 = _mm256_sub_ps(_mm256_sub_ps(one, w0), w1);
                const __m256 cover = _mm256_and_ps(_mm256_and_ps(_mm256_cmp_ps(w0, eps, _CMP_NLT_UQ), _mm256_cmp_ps(w1, eps, _CMP_NLT_UQ)),
                                                   _mm256_cmp_ps(w2, eps, _CMP_NLT_UQ));
                __m256i live = _mm256_and_si256(_mm256_castps_si256(cover), _mm256_and_si256(_mm256_cmpgt_epi32(vxLast, xi), _mm256_cmpgt_epi32(xi, vxFirst)));
                if (_mm256_testz_si256(live, live))
                    continue;
                const uint32_t ux = static_cast<uint32_t>(x);
                const uint32_t page = (ux >> 6) * 2048u, bx = static_cast<uint32_t>(kSwzBX[(ux >> 3) & 7u]);
                const uint32_t zAt = ((zBase + page + (bx ^ 1024u)) * 4u) & (GSMem::MEMORY_SIZE - 4u);
                __m256i zv = izero, zOld = izero;
                if (depthRead || ringZWrite)
                {
                    zv = _mm256_set_m128i(zHalf(_mm256_extractf128_ps(w0, 1), _mm256_extractf128_ps(w1, 1), _mm256_extractf128_ps(w2, 1)),
                                          zHalf(_mm256_castps256_ps128(w0), _mm256_castps256_ps128(w1), _mm256_castps256_ps128(w2)));
                    const __m256i zl = _mm256_load_si256(reinterpret_cast<const __m256i *>(vram + zAt));
                    const __m256i zh = _mm256_load_si256(reinterpret_cast<const __m256i *>(vram + zAt + 32u));
                    zOld = _mm256_permute4x64_epi64(kOdd ? _mm256_unpackhi_epi64(zl, zh) : _mm256_unpacklo_epi64(zl, zh), 0xD8);
                    if (depthRead)
                    {
                        const __m256i zs = _mm256_xor_si256(zv, signBit);
                        const __m256i ss = _mm256_xor_si256(kZ24 ? _mm256_and_si256(zOld, lo24) : zOld, signBit);
                        live = _mm256_and_si256(live, ztst == 3u ? _mm256_cmpgt_epi32(zs, ss) : _mm256_xor_si256(_mm256_cmpgt_epi32(ss, zs), allOnes));
                        if (_mm256_testz_si256(live, live))
                            continue;
                    }
                }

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
                    const __m256 iq = interp(cq0, cq1, cq2, w0, w1, w2);
                    const __m256 q = _mm256_blendv_ps(one, iq, _mm256_cmp_ps(_mm256_and_ps(iq, absMask), qMin, _CMP_GT_OQ));
                    const __m256 invQ = _mm256_div_ps(one, q);
                    texU = _mm256_mul_ps(_mm256_mul_ps(interp(cs0, cs1, cs2, w0, w1, w2), invQ), texWf);
                    texV = _mm256_mul_ps(_mm256_mul_ps(interp(ct0, ct1, ct2, w0, w1, w2), invQ), texHf);
                }
                const __m256 sU = _mm256_sub_ps(texU, half);
                const __m256 sV = _mm256_sub_ps(texV, half);
                const __m256i iu0 = _mm256_cvttps_epi32(_mm256_floor_ps(sU));
                const __m256i iv0 = _mm256_cvttps_epi32(_mm256_floor_ps(sV));
                // x order 0 1 4 5 | 2 3 6 7, so that a lane's four values are one half of the frame's pairs.
                const __m256 fx = _mm256_castpd_ps(_mm256_permute4x64_pd(_mm256_castps_pd(_mm256_sub_ps(sU, _mm256_cvtepi32_ps(iu0))), 0xD8));
                const __m256 fy = _mm256_castpd_ps(_mm256_permute4x64_pd(_mm256_castps_pd(_mm256_sub_ps(sV, _mm256_cvtepi32_ps(iv0))), 0xD8));
                const __m256i cell = _mm256_add_epi32(wrapU == 0u ? _mm256_and_si256(iu0, uMaskR) : _mm256_min_epi32(_mm256_max_epi32(iu0, vLeft), vTop), ione);
                alignas(32) uint32_t at0[8];
                alignas(32) uint32_t at1[8];
                _mm256_store_si256(reinterpret_cast<__m256i *>(at0), _mm256_add_epi32(_mm256_sll_epi32(wrapCoord8(iv0, wrapV, vMaskR, vminV, vmaxV), ringShift), cell));
                _mm256_store_si256(reinterpret_cast<__m256i *>(at1), _mm256_add_epi32(_mm256_sll_epi32(wrapCoord8(_mm256_add_epi32(iv0, ione), wrapV, vMaskR, vminV, vmaxV), ringShift), cell));
                // bilinearChannel for the four channels of pixels i and j.
                auto two = [&](int i, int j, __m256 ax, __m256 ay) [[msvc::forceinline]]
                {
                    const float *const pi = pairs[codes[at0[i]]], *const pj = pairs[codes[at0[j]]];
                    const float *const qi = pairs[codes[at1[i]]], *const qj = pairs[codes[at1[j]]];
                    const __m256 c0 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(pi)), _mm_load_ps(pj), 1);
                    const __m256 d0 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(pi + 4)), _mm_load_ps(pj + 4), 1);
                    const __m256 c1 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(qi)), _mm_load_ps(qj), 1);
                    const __m256 d1 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_load_ps(qi + 4)), _mm_load_ps(qj + 4), 1);
                    const __m256 top = _mm256_add_ps(c0, _mm256_mul_ps(d0, ax));
                    const __m256 bottom = _mm256_add_ps(c1, _mm256_mul_ps(d1, ax));
                    const __m256 res = _mm256_add_ps(top, _mm256_mul_ps(_mm256_sub_ps(bottom, top), ay));
                    // trunc + (rest >= 0.5): as bilinearChannel for res >= 0; below 0, NaN and >= 2^31 end up <= 0 there and here.
                    const __m256i n = _mm256_cvttps_epi32(res);
                    return _mm256_sub_epi32(n, _mm256_castps_si256(_mm256_cmp_ps(_mm256_sub_ps(res, _mm256_cvtepi32_ps(n)), v05, _CMP_GE_OQ)));
                };
                __m256i X = _mm256_packs_epi32(two(0, 2, _mm256_shuffle_ps(fx, fx, 0x00), _mm256_shuffle_ps(fy, fy, 0x00)),
                                               two(1, 3, _mm256_shuffle_ps(fx, fx, 0x55), _mm256_shuffle_ps(fy, fy, 0x55)));
                __m256i Y = _mm256_packs_epi32(two(4, 6, _mm256_shuffle_ps(fx, fx, 0xAA), _mm256_shuffle_ps(fy, fy, 0xAA)),
                                               two(5, 7, _mm256_shuffle_ps(fx, fx, 0xFF), _mm256_shuffle_ps(fy, fy, 0xFF)));
                X = _mm256_min_epi16(_mm256_max_epi16(X, zero), c255);
                Y = _mm256_min_epi16(_mm256_max_epi16(Y, zero), c255);
                // MODULATE
                __m256i colX = flat, colY = flat;
                if (iip)
                {
                    const __m256i r = clamp255(_mm256_cvttps_epi32(interp(cr0, cr1, cr2, w0, w1, w2)));
                    const __m256i g = clamp255(_mm256_cvttps_epi32(interp(cg0, cg1, cg2, w0, w1, w2)));
                    const __m256i b = clamp255(_mm256_cvttps_epi32(interp(cb0, cb1, cb2, w0, w1, w2)));
                    const __m256i a = clamp255(_mm256_cvttps_epi32(interp(ca0, ca1, ca2, w0, w1, w2)));
                    const __m256i rg = _mm256_permute4x64_epi64(_mm256_or_si256(r, _mm256_slli_epi32(g, 16)), 0xD8);
                    const __m256i ba = _mm256_permute4x64_epi64(_mm256_or_si256(b, _mm256_slli_epi32(a, 16)), 0xD8);
                    colX = _mm256_unpacklo_epi32(rg, ba);
                    colY = _mm256_unpackhi_epi32(rg, ba);
                }
                X = _mm256_min_epu16(_mm256_srli_epi16(_mm256_mullo_epi16(X, colX), 7), c255);
                Y = _mm256_min_epu16(_mm256_srli_epi16(_mm256_mullo_epi16(Y, colY), 7), c255);
                if (!tcc)
                {
                    X = _mm256_blend_epi16(X, colX, 0x88);
                    Y = _mm256_blend_epi16(Y, colY, 0x88);
                }
                // Blend: ((A - B) * C >> 7) + D, the product as mulhi((A - B) << 6, C << 3).
                const uint32_t at = ((fbBase + page + bx) * 4u) & (GSMem::MEMORY_SIZE - 4u);
                uint8_t *const p = vram + at;
                const __m256i lo = _mm256_load_si256(reinterpret_cast<const __m256i *>(p));
                const __m256i hi = _mm256_load_si256(reinterpret_cast<const __m256i *>(p + 32));
                const __m256i dX = kOdd ? _mm256_unpackhi_epi8(lo, zero) : _mm256_unpacklo_epi8(lo, zero);
                const __m256i dY = kOdd ? _mm256_unpackhi_epi8(hi, zero) : _mm256_unpacklo_epi8(hi, zero);
                auto mix = [&](__m256i cs, __m256i cd) [[msvc::forceinline]]
                {
                    const __m256i A = asel == 0u ? cs : asel == 1u ? cd : zero;
                    const __m256i B = bsel == 0u ? cs : bsel == 1u ? cd : zero;
                    const __m256i D = dsel == 0u ? cs : dsel == 1u ? cd : zero;
                    const __m256i C = csel == 0u ? _mm256_slli_epi16(_mm256_shuffle_epi8(cs, alphaOf), 3) : fixed;
                    return _mm256_add_epi16(_mm256_mulhi_epi16(_mm256_slli_epi16(_mm256_sub_epi16(A, B), 6), C), D);
                };
                const __m256i old = kOdd ? _mm256_unpackhi_epi64(lo, hi) : _mm256_unpacklo_epi64(lo, hi);
                const __m256i out = _mm256_or_si256(_mm256_and_si256(_mm256_packus_epi16(mix(X, dX), mix(Y, dY)), lo24), _mm256_and_si256(old, hi8));
                const uint32_t m = static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(live)));
                constexpr uint32_t kOff = kOdd ? 8u : 0u;
                if (m == 0xFFu)
                {
                    const __m128i l = _mm256_castsi256_si128(out), h = _mm256_extracti128_si256(out, 1);
                    _mm_storel_epi64(reinterpret_cast<__m128i *>(p + kOff), l);
                    _mm_storeh_pd(reinterpret_cast<double *>(p + kOff + 32), _mm_castsi128_pd(l));
                    _mm_storel_epi64(reinterpret_cast<__m128i *>(p + kOff + 16), h);
                    _mm_storeh_pd(reinterpret_cast<double *>(p + kOff + 48), _mm_castsi128_pd(h));
                }
                else
                {
                    alignas(32) uint32_t fo[8];
                    _mm256_store_si256(reinterpret_cast<__m256i *>(fo), _mm256_permute4x64_epi64(out, 0xD8));
                    for (uint32_t r = m; r != 0u; r &= r - 1u)
                    {
                        const uint32_t i = _tzcnt_u32(r);
                        store32(p + kOff + static_cast<uint32_t>(kSwzCX[i]) * 4u, fo[i]);
                    }
                }
                if (ringZWrite)
                {
                    alignas(32) uint32_t zo[8];
                    _mm256_store_si256(reinterpret_cast<__m256i *>(zo), kZ24 ? _mm256_or_si256(_mm256_and_si256(zOld, hi8), _mm256_and_si256(zv, lo24)) : zv);
                    for (uint32_t r = m; r != 0u; r &= r - 1u)
                    {
                        const uint32_t i = _tzcnt_u32(r);
                        store32(vram + zAt + kOff + static_cast<uint32_t>(kSwzCX[i]) * 4u, zo[i]);
                    }
                }
            }
        };

        constexpr float kEdgeEpsilon = 1.0e-4f;
        for (int y = nextMyRow(su.minY); y <= su.maxY; y = nextMyRow(y + 1))
        {
            
''')

rep('''            const __m256i vxLimit = _mm256_set1_epi32(xEnd + 1);

            for (int x = xBegin; x <= xEnd; x += 8)
''', '''            const __m256i vxLimit = _mm256_set1_epi32(xEnd + 1);
            if constexpr (kRing)
            {
                if (ring)
                {
                    const uint32_t pair = yc - (yy & 1u) * 2u;
                    const uint32_t fbBase = ((fbpBlock >> 5) + (yy >> 5) * fbw) * 2048u + (fbpBlock & 31u) * 64u + pair + by;
                    const uint32_t zBase = ((zbpBlock >> 5) + (yy >> 5) * fbw) * 2048u + (zbpBlock & 31u) * 64u + pair + (by ^ 512u);
                    if (yy & 1u)
                        ringRow(std::true_type{}, y, xBegin, xEnd, vb0, vb1, fbBase, zBase);
                    else
                        ringRow(std::false_type{}, y, xBegin, xEnd, vb0, vb1, fbBase, zBase);
                    continue;
                }
            }

            for (int x = xBegin; x <= xEnd; x += 8)
''')
p.write_text(t); print('patched')
