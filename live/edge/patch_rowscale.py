"""patch_rowscale.py: edits patch_rowsprite.py's result: also sprites scaled from top to bottom (two rows mixed) and, without filter, across. In = out = GS_CPU_BACKEND_row.cpp"""
from pathlib import Path
import sys
p=Path(__file__).resolve().parent/'GS_CPU_BACKEND_row.cpp'; s=p.read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
sub("""        int du, dv;          // texel = pixel + this
""","""        int du, dv;          // texel = pixel + this, unless ...
        bool colTable, rowTable; // ... scaled: looked up per column (one texel) / per row (one texel, or two mixed)
        int fromX, fromY, spanX, spanY;
""")
sub("""    // Can the 8-wide code draw it""","""    // The sums of tapOf in drawSpriteFast for one axis: first texel before wrapping, and the weight of the next one in sixteenths.
    __forceinline int rowTap(bool lin, int p, int from, float span, float a0, float a1, int &f16)
    {
        const float t = (static_cast<float>(p - from) + 0.5f) / span;
        const float texF = a0 + (a1 - a0) * t;
        const int fixed = clampInt(static_cast<int>((texF * 16.0f) + 0.5f), 0, 0xFFFF);
        const int at = lin ? fixed - 8 : fixed;
        f16 = lin ? at & 15 : 0;
        return at >> 4;
    }
    // Texels of a scaled axis: monotone, so the ends tell. Repeat and clamp only. lo, hi: the texels used, after clamping.
    bool rowScaled(bool lin, int p0, int p1, int from, int span, int t0, int t1, int size, uint32_t mode, int &lo, int &hi)
    {
        int f = 0, a = rowTap(lin, p0, from, static_cast<float>(span), static_cast<float>(t0), static_cast<float>(t1), f), b = rowTap(lin, p1, from, static_cast<float>(span), static_cast<float>(t0), static_cast<float>(t1), f);
        if (a > b)
            std::swap(a, b);
        if (lin)
            ++b;
        if (mode > 1u || size <= 0 || (mode == 0u && (a < 0 || b >= size)))
            return false;
        lo = clampInt(a, 0, size - 1);
        hi = clampInt(b, 0, size - 1);
        return true;
    }

    // Can the 8-wide code draw it""")
sub("""        const bool texAlpha = r.tex && tex.tcc != 0u;
""","""        r.colTable = r.rowTable = false;
        r.fromX = x0;
        r.fromY = y0;
        r.spanX = spanX;
        r.spanY = spanY;
        int tx1 = 0, ty0 = 0, ty1 = 0; // texels reached
        const bool texAlpha = r.tex && tex.tcc != 0u;
""")
a=s.index("            if (!rowAxis(r.x0, r.x1, x0, spanX, v0.u >> 4"); b=s.index("        // What is written must be the same for every pixel.")
s=s[:a]+"""            int tx0 = 0;
            if (!rowAxis(r.x0, r.x1, x0, spanX, v0.u >> 4, v1.u >> 4, state.textureWidth, static_cast<uint32_t>(c & 3u),
                         static_cast<int>((c >> 4) & 0x3FFu), static_cast<int>((c >> 14) & 0x3FFu), r.du) ||
                (r.du & 7) != 0)
            {
                r.colTable = true;
                if (state.linearFilter || (tex.tbp0 & 31u) != 0u || r.x1 - r.x0 >= 2048 ||
                    !rowScaled(false, r.x0, r.x1, x0, spanX, v0.u >> 4, v1.u >> 4, state.textureWidth, static_cast<uint32_t>(c & 3u), tx0, tx1))
                    return false;
            }
            else
                tx1 = r.x1 + r.du;
            if (!rowAxis(r.y0, r.y1, y0, spanY, v0.v >> 4, v1.v >> 4, state.textureHeight, static_cast<uint32_t>((c >> 2) & 3u),
                         static_cast<int>((c >> 24) & 0x3FFu), static_cast<int>((c >> 34) & 0x3FFu), r.dv))
            {
                r.rowTable = true;
                if (!rowScaled(state.linearFilter, r.y0, r.y1, y0, spanY, v0.v >> 4, v1.v >> 4, state.textureHeight, static_cast<uint32_t>((c >> 2) & 3u), ty0, ty1))
                    return false;
            }
            else
            {
                ty0 = r.y0 + r.dv;
                ty1 = r.y1 + r.dv;
            }
        }

"""+s[b:]
sub("""            if (static_cast<uint32_t>(r.x1 + r.du) >= std::max<uint32_t>(tex.tbw, 1u) * 64u || tex.tbw == 0u ||
                !bufferRange(tex.tbp0, tex.tbw, static_cast<uint32_t>(r.x1 + r.du), static_cast<uint32_t>(r.y0 + r.dv), static_cast<uint32_t>(r.y1 + r.dv), tLo, tHi))
""","""            if (static_cast<uint32_t>(tx1) >= static_cast<uint32_t>(tex.tbw) * 64u ||
                !bufferRange(tex.tbp0, tex.tbw, static_cast<uint32_t>(tx1), static_cast<uint32_t>(ty0), static_cast<uint32_t>(ty1), tLo, tHi))
""")
sub("""    __declspec(noinline) void drawRowSprite(""","""    // Texels of columns x .. x + 7 in the row that starts at 'row', in rowLoad's order: from the table of column addresses, or a whole group.
    __forceinline __m256i rowTexels(const uint8_t *texMem, const Row32 &tr, bool odd, const int32_t *cols, int x, int du)
    {
        if (!cols)
            return rowLoad(texMem + (tr.byteAddr(static_cast<uint32_t>(x + du)) & ~63u), odd);
        // Page and row first, then the column: the two parts of an address add up in a buffer that starts on a page.
        const uint8_t *const base = texMem + (static_cast<size_t>(tr.pageRow) * 2048u + tr.table[0]) * 4u;
        return _mm256_i32gather_epi32(reinterpret_cast<const int *>(base), _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cols)), 4);
    }
    __forceinline __m256i rowMix(__m256i a, __m256i b, __m256i f) // (16 a + (b - a) f + 8) / 16: bilinear() with one weight in sixteenths
    {
        return _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(_mm256_slli_epi16(a, 4), _mm256_mullo_epi16(_mm256_sub_epi16(b, a), f)), _mm256_set1_epi16(8)), 4);
    }

    __declspec(noinline) void drawRowSprite(""")
sub("""        for (int y = nextMyRow(r.y0); y <= r.y1; y = nextMyRow(y + 1))
        {
            const Row32 fr = row32(g_pageC32, r.fbp""","""        // Scaled across: addresses of the texels of columns gx0 .., in the order of rowLoad.
        alignas(32) int32_t colAt[2048 + 16];
        if (r.colTable)
        {
            static constexpr int kPlace[8] = {0, 1, 4, 5, 2, 3, 6, 7}; // where pixel i of a group goes
            for (int x = gx0; x <= gx1 + 7; ++x)
            {
                int f = 0;
                const int t = clampInt(rowTap(false, clampInt(x, r.x0, r.x1), r.fromX, static_cast<float>(r.spanX), static_cast<float>(batch.vertices[0].u >> 4), static_cast<float>(v.u >> 4), f), 0, state.textureWidth - 1);
                const int i = x - gx0;
                colAt[(i & ~7) + kPlace[i & 7]] = (t >> 6) * 2048 + g_pageC32[0][0][t & 63];
            }
        }
        const bool lin = state.linearFilter;

        for (int y = nextMyRow(r.y0); y <= r.y1; y = nextMyRow(y + 1))
        {
            const Row32 fr = row32(g_pageC32, r.fbp""")
sub("""            const int ty = y + r.dv;
""","""            int ty = y + r.dv, ty2 = 0, f16 = 0;
            if (r.rowTable)
            {
                const int t = rowTap(lin, y, r.fromY, static_cast<float>(r.spanY), static_cast<float>(batch.vertices[0].v >> 4), static_cast<float>(v.v >> 4), f16);
                ty = clampInt(t, 0, state.textureHeight - 1);
                ty2 = clampInt(t + 1, 0, state.textureHeight - 1);
            }
            const Row32 tr2 = row32(g_pageC32, tex.tbp0, tex.tbw, static_cast<uint32_t>(ty2));
            const __m256i f2 = _mm256_set1_epi16(static_cast<short>(f16));
""")
a=s.index("                    c = rowLoad(texMem + (tr.byteAddr("); b=s.index("                    if (modulate && !sameColour)")
s=s[:a]+"""                    const int32_t *const cols = r.colTable ? colAt + (x - gx0) : nullptr;
                    c = rowTexels(texMem, tr, todd, cols, x, r.du);
                    __m256i c2 = f16 != 0 ? rowTexels(texMem, tr2, (ty2 & 1) != 0, cols, x, r.du) : c;
                    if (r.tex24)
                    {
                        c = _mm256_and_si256(c, lo24);
                        c = _mm256_or_si256(c, aem ? _mm256_andnot_si256(_mm256_cmpeq_epi32(c, zero), ta0) : ta0);
                        c2 = _mm256_and_si256(c2, lo24);
                        c2 = _mm256_or_si256(c2, aem ? _mm256_andnot_si256(_mm256_cmpeq_epi32(c2, zero), ta0) : ta0);
                    }
                    if (f16 != 0)
                        c = _mm256_packus_epi16(rowMix(_mm256_unpacklo_epi8(c, zero), _mm256_unpacklo_epi8(c2, zero), f2),
                                                rowMix(_mm256_unpackhi_epi8(c, zero), _mm256_unpackhi_epi8(c2, zero), f2));
"""+s[b:]
sub("""                        const uint32_t base = (*t)[b][y][x & ~7u];
""","""                        const uint32_t base = (*t)[b][y][x & ~7u];
                        if (g_pageC32[0][y][x] != g_pageC32[0][y][0] + g_pageC32[0][0][x])
                        {
                            std::fprintf(stderr, "[gs-row] unexpected layout: off\\n");
                            return false;
                        }
""")
p.write_text(s,encoding='utf-8')
