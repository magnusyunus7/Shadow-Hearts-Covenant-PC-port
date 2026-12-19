# patch_ringrows.py (claude-ringskip, after patch_ringskip.py): the glow row for small layers too. The texture is unpacked
# row by row, only the rows a screen line can touch, instead of whole before the triangle, so it pays from a few hundred
# pixels on. PS2X_GS_RING_SMALL=0 = whole textures and big layers only, as before; N = pixels per drawing thread from which
# a layer takes this row.
from pathlib import Path
p = Path('GS_CPU_BACKEND.cpp'); t = p.read_text()
def rep(old, new):
    global t
    assert t.count(old) == 1, (t.count(old), old[:80])
    t = t.replace(old, new)
rep('''    inline bool ringTri()
    {''', '''    inline int ringSmall()
    {
        static const int n = []
        {
            const char *v = std::getenv("PS2X_GS_RING_SMALL");
            const int k = v && v[0] >= '0' && v[0] <= '9' ? std::atoi(v) : 64;
            std::fprintf(stderr, "[gs-ring] small glow layers: %s\\n", k ? "texture rows unpacked as needed" : "general row (PS2X_GS_RING_SMALL=0)");
            return k;
        }();
        return n;
    }

    inline bool ringTri()
    {''')
rep('''        __m128i ringShift = _mm_setzero_si128();
''', '''        __m128i ringShift = _mm_setzero_si128();
        uint64_t rowsHave[2] = {0u, 0u}; // unpacked texture rows
        bool rowsAll = true;
''')
rep('''static_cast<float>(cw) * static_cast<float>(ch)) >= static_cast<float>(texW * texH) * 0.25f * rows)
            {''', '''static_cast<float>(cw) * static_cast<float>(ch)) >= (ringSmall() != 0 ? static_cast<float>(ringSmall()) : static_cast<float>(texW * texH) * 0.25f) * rows)
            {''')
# the unpacking of one row becomes a function of v
a = '''                for (int v = 0; v < texH; ++v)
                {
                    const uint32_t vv = static_cast<uint32_t>(v);
                    const uint32_t odd = vv & 1u;
'''
assert t.count(a) == 1
i = t.index(a); e = '''                    out[0] = static_cast<uint8_t>(first | (first << 4));
                }
'''
assert t.count(e) == 1
j = t.index(e) + len(e); body = t[i + len('''                for (int v = 0; v < texH; ++v)
                {
'''):j - len('                }\n')]
t = t[:i] + '''                rowsAll = ringSmall() == 0;
                if (rowsAll)
                    for (int v = 0; v < texH; ++v)
                        ringUnpack(s, v);
''' + t[j:]
rep('''        if constexpr (kRing)
        {
            const bool allPass''', '''        auto ringUnpack = [&](RingScratch &s, int v) [[msvc::noinline]]
        {
            if constexpr (kRing)
            {
''' + '\n'.join(l[4:] if l.startswith('    ') else l for l in body.split('\n')) + '''            }
        };
        if constexpr (kRing)
        {
            const bool allPass''')
# rows of one screen line
rep('''        // One row of such a triangle, x in groups of 8''', '''        // The texture rows the covered pixels xBegin..xEnd of a line can read: v runs one way between the two ends while Q
        // stays above 0, so the ends give the range; one row more on each side for the rounding.
        auto ringRows = [&](int xBegin, int xEnd, __m256 vb0, __m256 vb1) [[msvc::noinline]]
        {
            const __m256i xi = _mm256_setr_epi32(xBegin, xEnd, xBegin, xEnd, xBegin, xEnd, xBegin, xEnd);
            const __m256 dx = _mm256_sub_ps(_mm256_add_ps(_mm256_cvtepi32_ps(xi), half), vfx2);
            const __m256 w0 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a0, dx), vb0), wind), inv);
            const __m256 w1 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(a1, dx), vb1), wind), inv);
            const __m256 w2 = _mm256_sub_ps(_mm256_sub_ps(one, w0), w1);
            alignas(32) float at[8], q[8];
            if (fst)
            {
                _mm256_store_ps(at, _mm256_div_ps(interp(cv0, cv1, cv2, w0, w1, w2), sixteen));
                q[0] = q[1] = 1.0f;
            }
            else
            {
                const __m256 iq = interp(cq0, cq1, cq2, w0, w1, w2);
                _mm256_store_ps(q, iq);
                _mm256_store_ps(at, _mm256_mul_ps(_mm256_div_ps(interp(ct0, ct1, ct2, w0, w1, w2), iq), texHf));
            }
            const float lo = std::min(at[0], at[1]), hi = std::max(at[0], at[1]);
            int from = 0, to = texH - 1;
            bool every = true;
            // fst: below 0 the 16-bit coordinate wraps. Far away the rounding is more than a row.
            if (q[0] > 1.0e-6f && q[1] > 1.0e-6f && lo >= (fst ? 0.0f : -16384.0f) && hi <= (fst ? 4095.0f : 16384.0f))
            {
                from = static_cast<int>(std::floor(lo - 0.5f)) - 1;
                to = static_cast<int>(std::floor(hi - 0.5f)) + 2;
                every = to - from + 1 >= texH && wrapV == 0u;
                if (wrapV != 0u)
                {
                    from = clampInt(from, 0, texH - 1);
                    to = clampInt(to, 0, texH - 1);
                    every = from == 0 && to == texH - 1;
                }
            }
            if (every)
            {
                from = 0;
                to = texH - 1;
                rowsAll = true;
            }
            for (int r = from; r <= to; ++r)
            {
                const int v = r & (texH - 1);
                if ((rowsHave[v >> 6] >> (v & 63)) & 1u)
                    continue;
                rowsHave[v >> 6] |= 1ull << (v & 63);
                ringUnpack(ringScratch(), v);
            }
        };
        // One row of such a triangle, x in groups of 8''')
rep('''                if (ring)
                {
                    const uint32_t pair''', '''                if (ring)
                {
                    if (!rowsAll)
                        ringRows(xBegin, xEnd, vb0, vb1);
                    const uint32_t pair''')
# two words of flags: at most 128 rows, and a power of two for the mask
rep('''texW * texH <= 128 * 128 && (texW & (texW - 1)) == 0 && ringTri()''', '''texW * texH <= 128 * 128 && (texW & (texW - 1)) == 0 && (ringSmall() == 0 || (texH <= 128 && (texH & (texH - 1)) == 0)) && ringTri()''')
p.write_text(t); print('patched rows')
