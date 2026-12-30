"""patch_rowsprite.py [in] [out]: GS_CPU_BACKEND over claude-swgs/GS_CPU_BACKEND_tight.cpp. Sprites whose texels lie one to one on their pixels (full-screen
copies, blends, clears) are drawn eight pixels at a time by the helpers, and no longer by the graphics chip, for which every helper had to stop.
PS2X_GS_ROW_SPRITE=0 = as before. Also ps2x_gsSpriteDoesNothing (blends with alpha 0) for the front end; PS2X_GS_SKIP_NOTHING=0 = off."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; a=sys.argv[1:]
s=Path(a[0] if a else h.parent/'claude-swgs'/'GS_CPU_BACKEND_tight.cpp').read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
sub("""void GSCpuBackend::DrawSprite(const GSPrimitiveBatch &batch)
{
""","""// ---- claude-swboss: sprites one to one on their pixels, 8 at a time ------------------------------
namespace fastras
{
    bool rowSpriteSetting()
    {
        const char *v = std::getenv("PS2X_GS_ROW_SPRITE");
        const bool enabled = !(v && v[0] == '0');
        std::fprintf(stderr, "[gs-row] full-screen sprites are drawn by %s\\n", enabled ? "the helpers, 8 pixels at a time" : "the graphics chip (PS2X_GS_ROW_SPRITE=0)");
        return enabled;
    }
    // The layout relied on: 8 pixels of a row are words 0 1 4 5 8 9 12 13 of a 64-byte group, or 2 3 6 7 10 11 14 15 on odd rows.
    bool rowSpriteLayout()
    {
        static constexpr uint32_t kCX[8] = {0u, 1u, 4u, 5u, 8u, 9u, 12u, 13u};
        for (uint32_t b = 0; b < 32u; ++b)
            for (uint32_t y = 0; y < 32u; ++y)
                for (uint32_t x = 0; x < 64u; ++x)
                    for (const PageTable32 *t : {&g_pageC32, &g_pageZ32})
                    {
                        const uint32_t base = (*t)[b][y][x & ~7u];
                        if ((*t)[b][y][x] != base + kCX[x & 7u] || (base & 15u) != (y & 1u) * 2u)
                        {
                            std::fprintf(stderr, "[gs-row] unexpected layout: off\\n");
                            return false;
                        }
                    }
        return true;
    }
    bool rowSpriteOn()
    {
        static const bool on = rowSpriteSetting() && enabled() && rowSpriteLayout();
        return on;
    }

    struct RowSprite
    {
        int x0, y0, x1, y1;  // drawn, inclusive
        int du, dv;          // texel = pixel + this
        uint32_t fbp, zbp, fbw;
        uint32_t z;
        bool tex, tex24, fb24, z24, writeZ, writeA, blend;
        uint8_t zMethod; // 1 = no comparison
    };

    // One axis: texel p + d for every pixel p in [lo, hi], with no second texel (tapOf in drawSpriteFast: a step of exactly one
    // texel a pixel puts every sample on p + 0.5, rounding included), and not changed by the wrap mode.
    bool rowAxis(int lo, int hi, int from, int span, int t0, int t1, int size, uint32_t mode, int rmin, int rmax, int &d)
    {
        d = t0 - from;
        const int a = lo + d, b = hi + d;
        if (t1 - t0 != span || a < 0 || b >= size || b > 4094)
            return false;
        return mode <= 1u || (mode == 2u && a >= rmin && b <= rmax);
    }

    // Can the 8-wide code draw it (r filled in)? cheap: asked for every sprite.
    bool rowSprite(const GSPrimitiveBatch &batch, RowSprite &r)
    {
        const GSDrawState &state = batch.state;
        const auto &ctx = state.context;
        if (batch.vertexCount < 2u || state.prim.type != GS_PRIM_SPRITE || state.prim.fge || ctx.frame.fbmsk != 0u || !formatsSupported(state))
            return false;
        const uint64_t test = ctx.test;
        r.fb24 = ctx.frame.psm == GS_PSM_CT24;
        if (!r.fb24 && (((test >> 14) & 1u) != 0u || (ctx.fba & 1ull) != 0ull))
            return false; // destination alpha test, FBA
        const GSVertex &v0 = batch.vertices[0], &v1 = batch.vertices[1];
        const int ofx = ctx.xyoffset.ofx >> 4, ofy = ctx.xyoffset.ofy >> 4;
        int x0 = static_cast<int>(v0.x) - ofx, y0 = static_cast<int>(v0.y) - ofy;
        int x1 = static_cast<int>(v1.x) - ofx, y1 = static_cast<int>(v1.y) - ofy;
        if (x0 > x1)
            std::swap(x0, x1);
        if (y0 > y1)
            std::swap(y0, y1);
        const int spanX = std::max(1, x1 - x0), spanY = std::max(1, y1 - y0);
        r.x0 = std::max<int>(x0, ctx.scissor.x0);
        r.y0 = std::max<int>(y0, ctx.scissor.y0);
        r.x1 = std::min<int>(x0 + spanX - 1, ctx.scissor.x1);
        r.y1 = std::min<int>(y0 + spanY - 1, ctx.scissor.y1);
        if (r.x0 > r.x1 || r.y0 > r.y1 || r.x0 < 0 || r.y0 < 0)
            return false;

        const auto &tex = ctx.tex0;
        r.tex = state.prim.tme;
        r.tex24 = false;
        r.du = r.dv = 0;
        const bool texAlpha = r.tex && tex.tcc != 0u;
        if (r.tex)
        {
            if (!state.prim.fst || (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || tex.tfx > 1u)
                return false;
            r.tex24 = tex.psm == GS_PSM_CT24;
            const uint64_t c = ctx.clamp;
            if (!rowAxis(r.x0, r.x1, x0, spanX, v0.u >> 4, v1.u >> 4, state.textureWidth, static_cast<uint32_t>(c & 3u),
                         static_cast<int>((c >> 4) & 0x3FFu), static_cast<int>((c >> 14) & 0x3FFu), r.du) ||
                (r.du & 7) != 0 ||
                !rowAxis(r.y0, r.y1, y0, spanY, v0.v >> 4, v1.v >> 4, state.textureHeight, static_cast<uint32_t>((c >> 2) & 3u),
                         static_cast<int>((c >> 24) & 0x3FFu), static_cast<int>((c >> 34) & 0x3FFu), r.dv))
                return false;
        }

        // What is written must be the same for every pixel.
        const bool zte = (test & (1ull << 16)) != 0u;
        const uint32_t atst = static_cast<uint32_t>((test >> 1) & 7u);
        r.zMethod = zte ? static_cast<uint8_t>((test >> 17) & 3u) : 1u;
        PixelWriteMask mask{};
        if (!texAlpha || (test & 1u) == 0u || atst <= 1u)
            mask = alphaWriteMask(test, v1.a, ctx.frame.psm);
        else if (!(r.fb24 && ((test >> 12) & 1u) != 0u && (!zte || ctx.zbuf.zmask)))
            return false;
        r.writeZ = zte && mask.writeDepth && !ctx.zbuf.zmask;
        r.writeA = mask.writeAlpha;
        if (r.zMethod == 0u || !mask.writeRgb)
            return false;
        r.z24 = ctx.zbuf.psm == GS_PSM_Z24;
        r.z = static_cast<uint32_t>(v1.z);

        r.blend = state.prim.abe;
        if (r.blend && (state.pabe || (ctx.alpha & 3u) == 3u || ((ctx.alpha >> 2) & 3u) == 3u || ((ctx.alpha >> 6) & 3u) == 3u ||
                        ((ctx.alpha >> 4) & 1u) != 0u))
            return false; // C = destination alpha (or reserved)

        // Frame and depth in memory, apart from each other.
        r.fbp = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
        r.zbp = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
        r.fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
        uint64_t fLo = 0, fHi = 0, zLo = 0, zHi = 0;
        if (static_cast<uint32_t>(r.x1) >= r.fbw * 64u ||
            !bufferRange(r.fbp, r.fbw, static_cast<uint32_t>(r.x1), static_cast<uint32_t>(r.y0), static_cast<uint32_t>(r.y1), fLo, fHi))
            return false;
        if ((r.writeZ || r.zMethod >= 2u) &&
            (!bufferRange(r.zbp, r.fbw, static_cast<uint32_t>(r.x1), static_cast<uint32_t>(r.y0), static_cast<uint32_t>(r.y1), zLo, zHi) ||
             !(zHi <= fLo || fHi <= zLo)))
            return false;
        if (r.tex)
        {
            // A 64-byte group of the texture must not run past the end of memory.
            uint64_t tLo = 0, tHi = 0;
            if (static_cast<uint32_t>(r.x1 + r.du) >= std::max<uint32_t>(tex.tbw, 1u) * 64u || tex.tbw == 0u ||
                !bufferRange(tex.tbp0, tex.tbw, static_cast<uint32_t>(r.x1 + r.du), static_cast<uint32_t>(r.y0 + r.dv), static_cast<uint32_t>(r.y1 + r.dv), tLo, tHi))
                return false;
        }
        return true;
    }

    // Pixels 0..7 as 0 1 4 5 | 2 3 6 7, from the group at p (64-byte aligned address).
    __forceinline __m256i rowLoad(const uint8_t *p, bool odd)
    {
        const __m256i lo = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(p));
        const __m256i hi = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(p + 32));
        return odd ? _mm256_unpackhi_epi64(lo, hi) : _mm256_unpacklo_epi64(lo, hi);
    }
    // Only the words of this row are stored: the other row of the group can be another strip's.
    __forceinline void rowStore(uint8_t *p, bool odd, __m256i n)
    {
        uint8_t *const q = p + (odd ? 8 : 0);
        const __m128i a = _mm256_castsi256_si128(n), b = _mm256_extracti128_si256(n, 1);
        _mm_storel_epi64(reinterpret_cast<__m128i *>(q), a);
        _mm_storel_epi64(reinterpret_cast<__m128i *>(q + 16), b);
        _mm_storeh_pd(reinterpret_cast<double *>(q + 32), _mm_castsi128_pd(a));
        _mm_storeh_pd(reinterpret_cast<double *>(q + 48), _mm_castsi128_pd(b));
    }
    __forceinline __m256i rowPick(uint32_t sel, __m256i cs, __m256i cd)
    {
        return sel == 0u ? cs : sel == 1u ? cd : _mm256_setzero_si256();
    }

    __declspec(noinline) void drawRowSprite(const GSPrimitiveBatch &batch, const RowSprite &r, uint8_t *vram, const uint8_t *texMem)
    {
        const GSDrawState &state = batch.state;
        const auto &ctx = state.context;
        const auto &tex = ctx.tex0;
        const GSVertex &v = batch.vertices[1];
        const __m256i zero = _mm256_setzero_si256(), ones = _mm256_set1_epi32(-1);
        const __m256i order = _mm256_setr_epi32(0, 1, 4, 5, 2, 3, 6, 7);
        const __m256i lo24 = _mm256_set1_epi32(0x00FFFFFF);
        const __m256i flat = _mm256_set1_epi32(static_cast<int>(pack32(v.r, v.g, v.b, v.a)));
        const __m256i flatA = _mm256_and_si256(flat, _mm256_set1_epi32(static_cast<int>(0xFF000000u)));
        const __m256i ta0 = _mm256_set1_epi32(static_cast<int>(static_cast<uint32_t>(state.texa.ta0) << 24));
        const bool aem = state.texa.aem, modulate = r.tex && tex.tfx == 0u, tcc = tex.tcc != 0u;
        const bool sameColour = v.r == 0x80u && v.g == 0x80u && v.b == 0x80u && (v.a == 0x80u || !tcc); // t * 0x80 >> 7 = t
        const __m256i shade16 = _mm256_slli_epi16(_mm256_unpacklo_epi8(flat, zero), 4);
        const uint32_t asel = ctx.alpha & 3u, bsel = (ctx.alpha >> 2) & 3u, csel = (ctx.alpha >> 4) & 3u, dsel = (ctx.alpha >> 6) & 3u;
        const __m256i fix16 = _mm256_set1_epi16(static_cast<short>(((ctx.alpha >> 32) & 0xFFu) << 4));
        // Bits of the frame buffer that stay.
        const __m256i keep = r.fb24 || !r.writeA ? _mm256_set1_epi32(static_cast<int>(0xFF000000u)) : zero;
        const __m256i keepZ = r.z24 ? _mm256_set1_epi32(static_cast<int>(0xFF000000u)) : zero;
        const __m256i zv = _mm256_set1_epi32(static_cast<int>(r.z)), zw = _mm256_andnot_si256(keepZ, zv);
        const bool useZ = r.writeZ || r.zMethod >= 2u;
        const bool readFrame = r.blend || r.fb24 || !r.writeA;
        const int gx0 = r.x0 & ~7, gx1 = r.x1 & ~7;
        const __m256i iota = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
        const __m256i first = _mm256_cmpgt_epi32(iota, _mm256_set1_epi32(r.x0 - gx0 - 1)), last = _mm256_cmpgt_epi32(_mm256_set1_epi32(r.x1 - gx1 + 1), iota);

        for (int y = nextMyRow(r.y0); y <= r.y1; y = nextMyRow(y + 1))
        {
            const Row32 fr = row32(g_pageC32, r.fbp, r.fbw, static_cast<uint32_t>(y));
            const Row32 zr = row32(g_pageZ32, r.zbp, r.fbw, static_cast<uint32_t>(y));
            const int ty = y + r.dv;
            const Row32 tr = r.tex ? row32(g_pageC32, tex.tbp0, tex.tbw, static_cast<uint32_t>(ty)) : fr;
            const bool odd = (y & 1) != 0, todd = (ty & 1) != 0;
            for (int x = gx0; x <= gx1; x += 8)
            {
                __m256i pass = ones;
                if (x == gx0)
                    pass = first;
                if (x == gx1)
                    pass = _mm256_and_si256(pass, last);
                pass = _mm256_permutevar8x32_epi32(pass, order);
                bool all = x != gx0 && x != gx1;
                uint8_t *const fp = vram + (fr.byteAddr(static_cast<uint32_t>(x)) & ~63u);
                uint8_t *zp = nullptr;
                __m256i zOld = zero;
                if (useZ)
                {
                    zp = vram + (zr.byteAddr(static_cast<uint32_t>(x)) & ~63u);
                    zOld = rowLoad(zp, odd);
                    if (r.zMethod >= 2u)
                    {
                        const __m256i stored = r.z24 ? _mm256_and_si256(zOld, lo24) : zOld;
                        const __m256i less = _mm256_xor_si256(_mm256_cmpeq_epi32(_mm256_max_epu32(zv, stored), zv), ones); // z < stored
                        const __m256i fail = r.zMethod == 3u ? _mm256_or_si256(less, _mm256_cmpeq_epi32(zv, stored)) : less;
                        pass = _mm256_andnot_si256(fail, pass);
                        if (_mm256_testz_si256(pass, pass))
                            continue;
                        all = false;
                    }
                }
                __m256i c = flat;
                if (r.tex)
                {
                    c = rowLoad(texMem + (tr.byteAddr(static_cast<uint32_t>(x + r.du)) & ~63u), todd);
                    if (r.tex24)
                    {
                        c = _mm256_and_si256(c, lo24);
                        __m256i ta = ta0;
                        if (aem)
                            ta = _mm256_andnot_si256(_mm256_cmpeq_epi32(c, zero), ta);
                        c = _mm256_or_si256(c, ta);
                    }
                    if (modulate && !sameColour)
                    {
                        const __m256i a = _mm256_mulhi_epu16(_mm256_slli_epi16(_mm256_unpacklo_epi8(c, zero), 5), shade16);
                        const __m256i b = _mm256_mulhi_epu16(_mm256_slli_epi16(_mm256_unpackhi_epi8(c, zero), 5), shade16);
                        c = _mm256_packus_epi16(a, b);
                    }
                    if (!tcc)
                        c = _mm256_or_si256(_mm256_and_si256(c, lo24), flatA);
                }
                const __m256i old = readFrame || !all ? rowLoad(fp, odd) : zero;
                if (r.blend)
                {
                    const __m256i s0 = _mm256_unpacklo_epi8(c, zero), s1 = _mm256_unpackhi_epi8(c, zero);
                    const __m256i d0 = _mm256_unpacklo_epi8(old, zero), d1 = _mm256_unpackhi_epi8(old, zero);
                    __m256i a0 = fix16, a1 = fix16;
                    if (csel == 0u)
                    {
                        a0 = _mm256_slli_epi16(_mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s0, 0xFF), 0xFF), 4);
                        a1 = _mm256_slli_epi16(_mm256_shufflehi_epi16(_mm256_shufflelo_epi16(s1, 0xFF), 0xFF), 4);
                    }
                    // (d << 5) * (a << 4) >> 16 = d * a >> 7, rounded down like the shift of an int
                    const __m256i m0 = _mm256_mulhi_epi16(_mm256_slli_epi16(_mm256_sub_epi16(rowPick(asel, s0, d0), rowPick(bsel, s0, d0)), 5), a0);
                    const __m256i m1 = _mm256_mulhi_epi16(_mm256_slli_epi16(_mm256_sub_epi16(rowPick(asel, s1, d1), rowPick(bsel, s1, d1)), 5), a1);
                    const __m256i n = _mm256_packus_epi16(_mm256_add_epi16(m0, rowPick(dsel, s0, d0)), _mm256_add_epi16(m1, rowPick(dsel, s1, d1)));
                    c = _mm256_or_si256(_mm256_and_si256(n, lo24), _mm256_andnot_si256(lo24, c));
                }
                c = _mm256_or_si256(_mm256_andnot_si256(keep, c), _mm256_and_si256(old, keep));
                if (!all)
                    c = _mm256_blendv_epi8(old, c, pass);
                rowStore(fp, odd, c);
                if (r.writeZ)
                {
                    __m256i zn = _mm256_or_si256(zw, _mm256_and_si256(zOld, keepZ));
                    if (!all)
                        zn = _mm256_blendv_epi8(zOld, zn, pass);
                    rowStore(zp, odd, zn);
                }
            }
        }
    }
}

// claude-swboss: a sprite that leaves memory as it is: a plain colour blended with weight 0, the game's fade when nothing is faded.
static bool skipNothingSetting()
{
    const char *v = std::getenv("PS2X_GS_SKIP_NOTHING");
    const bool enabled = !(v && v[0] == '0');
    std::fprintf(stderr, "[gs-row] blends of weight 0 are %s\\n", enabled ? "left out" : "drawn (PS2X_GS_SKIP_NOTHING=0)");
    return enabled;
}
bool ps2x_gsSpriteDoesNothing(const GSPrimitiveBatch &batch)
{
    static const bool on = skipNothingSetting();
    const GSDrawState &state = batch.state;
    if (state.prim.type != GS_PRIM_SPRITE || !state.prim.abe || state.prim.tme || batch.vertexCount < 2u || !on)
        return false;
    const auto &ctx = state.context;
    const uint32_t alpha = static_cast<uint32_t>(ctx.alpha & 0xFFu), weight = ((alpha >> 4) & 3u) == 0u ? batch.vertices[1].a : ((alpha >> 4) & 3u) == 2u ? static_cast<uint32_t>((ctx.alpha >> 32) & 0xFFu) : 1u;
    if (weight != 0u || ((alpha >> 6) & 3u) != 1u || (state.pabe && (batch.vertices[1].a & 0x80u) == 0u) || (ctx.frame.psm != GS_PSM_CT24 && ctx.frame.psm != GS_PSM_CT32))
        return false;
    const PixelWriteMask mask = classifyAlphaTest(ctx.test, batch.vertices[1].a, static_cast<uint8_t>(ctx.frame.psm));
    if (mask.writeAlpha && ctx.frame.psm == GS_PSM_CT32)
        return false;
    return !((ctx.test & (1ull << 16)) != 0u && mask.writeDepth && !ctx.zbuf.zmask);
}

// Called where DrawSprite is called, not in it: another block there would rename its local functions, which find their compiler profile by name.
static bool rowSpriteDrawn(const GSPrimitiveBatch &batch, uint8_t *vram)
{
    if (t_rowCount <= 1u || !vram || !fastras::rowSpriteOn())
        return false;
    fastras::RowSprite r;
    if (!fastras::rowSprite(batch, r))
        return false;
    fastras::drawRowSprite(batch, r, vram, fastras::t_ownTexSrc ? fastras::t_ownTexSrc : vram);
    return true;
}

void GSCpuBackend::DrawSprite(const GSPrimitiveBatch &batch)
{
""")
sub("""void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch)
{
""","""static bool rowSpriteDrawn(const GSPrimitiveBatch &batch, uint8_t *vram); // claude-swboss
void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch)
{
""")
sub("""        DrawSprite(batch);
""","""        rowSpriteDrawn(batch, m_vram) ? void() : DrawSprite(batch);
""")
sub("""    std::optional<SpriteDraw> job = prepareGpuSpriteAll(batch);
    if (job && min""","""    if (fastras::rowSpriteOn()) // claude-swboss
    {
        fastras::RowSprite r;
        if (fastras::rowSprite(batch, r))
            return std::nullopt;
    }
    std::optional<SpriteDraw> job = prepareGpuSpriteAll(batch);
    if (job && min""")
Path(a[1] if len(a)>1 else h/'GS_CPU_BACKEND_row.cpp').write_text(s,encoding='utf-8')
