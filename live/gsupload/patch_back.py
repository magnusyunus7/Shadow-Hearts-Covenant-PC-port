# claude-gsupload: GS_CPU_BACKEND.cpp: palettes decoded once per (palette load, run) instead of once
# per triangle and row strip, and strips go straight to their own rows.
from pathlib import Path
here = Path(__file__).resolve().parent
s = (here.parent / 'claude-menusprite' / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8')


def rep(a, b, n=1):
    global s
    assert s.count(a) == n, (s.count(a), a)
    s = s.replace(a, b)


rep('''    thread_local std::array<uint32_t, 256> t_paletteColors;
    thread_local std::array<uint64_t, 4> t_paletteValid;
''', '''    // claude-gsupload: kept while the run (t_drawRun, set by the frontend, 0 = unknown), the palette
    // snapshot and the TEX0/TEXA bits LookupCLUT uses stay the same.
    struct PalEntry
    {
        alignas(32) std::array<uint32_t, 256> colors;
        std::array<uint64_t, 4> valid{};
        bool full = false; // all 256 decoded
        const uint16_t *clut = nullptr;
        uint64_t run = 0;
        uint32_t tex = 0, texa = 0;
    };
    thread_local PalEntry t_palScratch;
    thread_local std::array<PalEntry, 8> t_palCache;
    thread_local PalEntry *t_pal = nullptr;
    thread_local uint64_t t_drawRun = 0u;
    inline PalEntry &palEntry()
    {
        if (!t_pal)
            t_pal = &t_palScratch;
        return *t_pal;
    }
    bool palCacheOn()
    {
        static const bool on = []
        {
            const char *v = std::getenv("PS2X_GS_PAL_CACHE");
            const bool enabled = !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-pal] palettes decoded %s\\n", enabled ? "once per run" : "for every primitive (PS2X_GS_PAL_CACHE=0)");
            return enabled;
        }();
        return on;
    }
''')
rep('''    float fabsQ(float q)
''', '''    // claude-gsupload: the first row >= y that rowIsMine (y itself below row 0, as rowIsMine
    // must decide those one by one).
    __forceinline int nextMyRow(int y)
    {
        const uint32_t count = t_rowCount;
        if (count <= 1u)
            return y;
        if (y < 0)
        {
            while (y < 0 && !rowIsMine(y))
                ++y;
            if (y < 0)
                return y;
        }
        const uint32_t band = static_cast<uint32_t>(y >> t_bandShift);
        const uint32_t mine = (count & (count - 1u)) == 0u ? (band & (count - 1u)) : band % count;
        if (mine == t_rowIndex)
            return y;
        const uint32_t ahead = t_rowIndex > mine ? t_rowIndex - mine : t_rowIndex + count - mine;
        return static_cast<int>((band + ahead) << t_bandShift);
    }

    float fabsQ(float q)
''')
for a, b, n in (('minY', 'maxY', 2), ('su.minY', 'su.maxY', 1), ('drawY0', 'drawY1', 4)):
    import re
    pat = re.compile(r'for \(int y = ' + re.escape(a) + r'; y <= ' + re.escape(b) + r'; \+\+y\)(\s*\{\s*)if \(!rowIsMine\(y\)\)\s*continue;')
    s, k = pat.subn(f'for (int y = nextMyRow({a}); y <= {b}; y = nextMyRow(y + 1))\\1', s)
    print(a, k)
    assert k == n, (a, k)
# nothing to draw in this strip: stop before the per-triangle setup
rep('''    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Speed: per row, narrow''', '''    maxY = clampInt(maxY, ctx.scissor.y0, ctx.scissor.y1);
    if (nextMyRow(minY) > maxY)
        return; // claude-gsupload: no row of this strip

    float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return;

    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    constexpr float kEdgeEpsilon = 1.0e-4f;

    // Speed: per row, narrow''', 2)
# palettes
rep('''        t_paletteValid = {};
    const auto &ctx''', '''        selectPalette(state);
    const auto &ctx''')
rep('''void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch)
{''', '''namespace
{
    // claude-gsupload: points t_pal at the palette of this draw.
    void selectPalette(const GSDrawState &state)
    {
        const auto &tex = state.context.tex0;
        if (t_drawRun == 0u || !t_clut || !palCacheOn())
        {
            t_pal = &t_palScratch;
            t_pal->valid = {};
            t_pal->full = false;
            return;
        }
        const uint32_t texKey = static_cast<uint32_t>(tex.cpsm) | (static_cast<uint32_t>(tex.csm) << 8) |
                                (static_cast<uint32_t>(tex.csa) << 16) | (static_cast<uint32_t>(tex.psm) << 24);
        const uint32_t texaKey = (state.texa.aem ? 1u : 0u) | (static_cast<uint32_t>(state.texa.ta0) << 8) |
                                 (static_cast<uint32_t>(state.texa.ta1) << 16);
        PalEntry &e = t_palCache[((reinterpret_cast<uintptr_t>(t_clut) >> 10) ^ tex.csa) & 7u];
        t_pal = &e;
        if (e.run == t_drawRun && e.clut == t_clut && e.tex == texKey && e.texa == texaKey)
            return;
        e.run = t_drawRun;
        e.clut = t_clut;
        e.tex = texKey;
        e.texa = texaKey;
        e.valid = {};
        e.full = false;
        if (tex.cpsm != GS_PSM_CT32)
            return; // decoded one by one as used
        const uint16_t *const clut = t_clut;
        if (isEightBitIndexedPsm(tex.psm))
        {
            if ((tex.csa & 0x0Fu) != 0u)
                return;
            // CSA 0: entry i, whichever CSM (LookupCLUT).
            for (uint32_t i = 0; i < 256u; ++i)
                e.colors[i] = static_cast<uint32_t>(clut[i]) | (static_cast<uint32_t>(clut[i + 256u]) << 16u);
            e.valid.fill(~uint64_t{0});
            e.full = true;
        }
        else
        {
            const uint32_t base = (static_cast<uint32_t>(tex.csa) & 0x0Fu) << 4u;
            for (uint32_t i = 0; i < 16u; ++i)
                e.colors[i] = static_cast<uint32_t>(clut[base + i]) | (static_cast<uint32_t>(clut[base + i + 256u]) << 16u);
            e.valid[0] = 0xFFFFu;
        }
    }
}

// claude-gsupload: the run this thread draws next (its palette snapshots do not change); 0 = unknown.
void ps2x_gsSetDrawRun(uint64_t run)
{
    t_drawRun = run;
}

void GSCpuBackend::DrawPrimitive(const GSPrimitiveBatch &batch)
{''')
rep('''            uint64_t &valid = t_paletteValid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                t_paletteColors[index] = Look''', '''            PalEntry &pe = palEntry();
            uint64_t &valid = pe.valid[index >> 6u];
            if ((valid & bit) == 0u)
            {
                pe.colors[index] = Look''')
rep('            return t_paletteColors[index];', '            return pe.colors[index];')
rep('''        uint32_t *const paletteColors = t_paletteColors.data();
        uint64_t *const paletteValid = t_paletteValid.data();''', '''        uint32_t *const paletteColors = palEntry().colors.data();
        uint64_t *const paletteValid = palEntry().valid.data();''', 2)
rep('''        bool palAll = false;
''', '''        const uint32_t *palTab = pal; // claude-gsupload
        bool palAll = false;
''')
rep('''            for (uint32_t i = 0; i < 16u; ++i)
                pal[i] = palette(static_cast<uint8_t>(i));
            pal16lo = _mm256_load_si256(reinterpret_cast<const __m256i *>(pal));
            pal16hi = _mm256_load_si256(reinterpret_cast<const __m256i *>(pal + 8));''', '''            if ((palEntry().valid[0] & 0xFFFFu) == 0xFFFFu)
                palTab = palEntry().colors.data();
            else
                for (uint32_t i = 0; i < 16u; ++i)
                    pal[i] = palette(static_cast<uint8_t>(i));
            pal16lo = _mm256_load_si256(reinterpret_cast<const __m256i *>(palTab));
            pal16hi = _mm256_load_si256(reinterpret_cast<const __m256i *>(palTab + 8));''')
rep('''            if (su.absDenom * 0.5f >= 384.0f * rows)
            {''', '''            if (palEntry().full)
            {
                palTab = palEntry().colors.data();
                palAll = true;
            }
            else if (su.absDenom * 0.5f >= 384.0f * rows)
            {''')
rep('reinterpret_cast<const int *>(pal), idx, 4)', 'reinterpret_cast<const int *>(palTab), idx, 4)')
assert 't_paletteColors' not in s and 't_paletteValid' not in s
(here / 'GS_CPU_BACKEND.cpp').write_text(s, encoding='utf-8')
