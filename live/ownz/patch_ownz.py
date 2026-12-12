# patch_ownz.py: claude-gsown's GS_CPU_BACKEND.cpp with more feedback sprites drawn on several threads.
# A sprite that reads the picture it draws into (blur, glow) is drawn by the serial-sprite threads when
# every texel a pixel reads is not drawn before that pixel in the one-thread order (row by row, left to
# right): the one-thread draw then reads only values from before the draw, through its page cache or
# not. The threads read their texels from a copy of those pages made before the draw, so a thread
# never sees a row another thread has already drawn. Before, only sprites whose pixels read nothing
# but their own texel were taken, and only 32-bit textures; now also 24-bit ones.
# PS2X_GS_OWNZ_OLD=1 = as before.
from pathlib import Path
here = Path(__file__).resolve().parent
src = here.parent / 'claude-gsown'


def sub(s, old, new, n=1):
    assert s.count(old) == n, (s.count(old), old)
    return s.replace(old, new)


s = (src / 'GS_CPU_BACKEND.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')

# Texture reads of the sprite drawer can come from a copy of VRAM.
s = sub(s, '''    template <class Palette, class GenericSample>
    __declspec(noinline) void drawSpriteFast(''',
        '''    thread_local const uint8_t *t_ownTexSrc = nullptr; // claude-ownz: texels from here instead of vram
    template <class Palette, class GenericSample>
    __declspec(noinline) void drawSpriteFast(''')
i = s.index('void drawSpriteFast(')
a = '        const Sampler<kTex, decltype(palette)> sampler(state, vram, serialCache, palette);'
j = s.index(a, i)
s = s[:j] + '        const Sampler<kTex, decltype(palette)> sampler(state, t_ownTexSrc ? t_ownTexSrc : vram, serialCache, palette);' + s[j + len(a):]

s = sub(s, '''        uint8_t *vram = nullptr;
        uint32_t minPixels = 2048;
    };''', '''        uint8_t *vram = nullptr;
        uint32_t minPixels = 2048;
        const uint8_t *texSrc = nullptr; // claude-ownz
    };

    inline bool ownzOld() // claude-ownz
    {
        static const bool old = []
        {
            const char *v = std::getenv("PS2X_GS_OWNZ_OLD");
            return v && v[0] == '1';
        }();
        return old;
    }''')
s = sub(s, '''        drawSpriteFast(*pool.batch, pool.vram, nullptr, noPalette, noGeneric);
        t_rowIndex = 0u;''', '''        t_ownTexSrc = pool.texSrc;
        drawSpriteFast(*pool.batch, pool.vram, nullptr, noPalette, noGeneric);
        t_ownTexSrc = nullptr;
        t_rowIndex = 0u;''')

s = sub(s, '''        const GSDrawState &state = batch.state;
        if (textureKind(state) != 3)
            return false;
        OwnPool *const pool = ownPool();''', '''        const GSDrawState &state = batch.state;
        const int kind = textureKind(state);
        if (kind != 3 && (ownzOld() || kind != 4))
            return false;
        OwnPool *const pool = ownPool();''')

# Each axis: keep the taps, say whether they are only the pixel's own texel.
s = sub(s, '''                if (!linear)
                {
                    const int c = wrapTextureCoordinate(static_cast<int>(texF), size, mode, rmin, rmax);
                    out[0] = out[1] = static_cast<int16_t>(c);
                    return c == p;
                }''', '''                if (!linear)
                {
                    const int c = wrapTextureCoordinate(static_cast<int>(texF), size, mode, rmin, rmax);
                    out[0] = out[1] = static_cast<int16_t>(c);
                    if (c != p)
                        ownOnly = false;
                    return c == p || !ownzOld();
                }''')
s = sub(s, '''                out[0] = static_cast<int16_t>(c0);
                out[1] = static_cast<int16_t>(c1);
                return f == 0.0f && c0 == p;
            };''', '''                out[0] = static_cast<int16_t>(c0);
                out[1] = static_cast<int16_t>(c1);
                if (!(f == 0.0f && c0 == p))
                    ownOnly = false;
                return (f == 0.0f && c0 == p) || !ownzOld();
            };''')
s = sub(s, '''            if (!state.prim.fst ||
                tbp != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != fbw)
                return false;''', '''            if (!state.prim.fst ||
                tbp != GSInternal::framePageBaseToBlock(ctx.frame.fbp) || ctx.tex0.tbw != fbw)
                return false;
            if (kind != 3 && ctx.frame.psm != GS_PSM_CT32 && ctx.frame.psm != GS_PSM_CT24)
                return false; // claude-ownz: texel (u, v) must be pixel (u, v)''')
s = sub(s, '''        const bool inPlace = texPages.overlaps(fbPages);
        thread_local std::vector<int16_t> colTex, rowTex;''', '''        const bool inPlace = texPages.overlaps(fbPages);
        bool ownOnly = true; // claude-ownz: every pixel reads only its own texel
        thread_local std::vector<int16_t> colTex, rowTex;''')
s = sub(s, '''                          static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), &rowTex[y * 2]))
                    return false;
        }''', '''                          static_cast<uint16_t>((clamp >> 24) & 0x3FFu), static_cast<uint16_t>((clamp >> 34) & 0x3FFu), &rowTex[y * 2]))
                    return false;
            if (!ownOnly)
            {
                // claude-ownz: every texel (cx, cy) pixel (x, y) reads must come at or after (x, y)
                // in the one-thread order: cy > y, or cy == y and cx >= x.
                bool colsAhead = true;
                // A second tap of weight 0 is looked up but does not change the colour.
                for (int x = dx0; x <= dx1 && colsAhead; ++x)
                    colsAhead = colTex[x * 2] >= x && (!colUse[x] || colTex[x * 2 + 1] >= x);
                for (int y = dy0; y <= dy1; ++y)
                {
                    const int r0 = rowTex[y * 2], r1 = rowUse[y] ? rowTex[y * 2 + 1] : r0;
                    if (std::min(r0, r1) < y || ((r0 == y || r1 == y) && !colsAhead))
                    {
                        if (std::getenv("PS2X_GS_OWNZ_DEBUG"))
                        {
                            int bx = -1;
                            for (int x = dx0; x <= dx1; ++x)
                                if (colTex[x * 2] < x || (colUse[x] && colTex[x * 2 + 1] < x)) { bx = x; break; }
                            std::fprintf(stderr, "[gs-ownz] taps: rect %d,%d-%d,%d y=%d rows %d,%d col x=%d -> %d,%d uv %d,%d-%d,%d lin=%d\\n", dx0, dy0, dx1, dy1, y, r0, r1, bx,
                                         bx >= 0 ? colTex[bx * 2] : 0, bx >= 0 ? colTex[bx * 2 + 1] : 0, int(v0.u >> 4), int(v0.v >> 4), int(v1.u >> 4), int(v1.v >> 4), int(linear));
                        }
                        return false;
                    }
                }
            }
        }''')

# Second tap weight per column/row: a tap of weight 0 does not change the colour.
s = sub(s, '''                            uint16_t rmin, uint16_t rmax, int16_t *out) -> bool
            {''', '''                            uint16_t rmin, uint16_t rmax, int16_t *out, uint8_t *used1) -> bool
            {
                *used1 = 0u; // claude-ownz: 1 = the second tap has weight''')
s = sub(s, '''                const float f = sm - static_cast<float>(i0);''', '''                const float f = sm - static_cast<float>(i0);
                *used1 = f != 0.0f ? 1u : 0u;''')
s = sub(s, '&colTex[x * 2]))', '&colTex[x * 2], &colUse[x]))')
s = sub(s, '&rowTex[y * 2]))', '&rowTex[y * 2], &rowUse[y]))')
s = sub(s, '''            colTex.resize(static_cast<size_t>(dx1 + 1) * 2u);''', '''            colTex.resize(static_cast<size_t>(dx1 + 1) * 2u);
            colUse.resize(static_cast<size_t>(dx1 + 1));
            rowUse.resize(static_cast<size_t>(dy1 + 1));''')
s = sub(s, '''        thread_local std::vector<int16_t> colTex, rowTex;''', '''        thread_local std::vector<int16_t> colTex, rowTex;
        thread_local std::vector<uint8_t> colUse, rowUse; // claude-ownz''')
# Copy the texture pages before the draw when pixels read other pixels' texels.
s = sub(s, '''        pool->batch = &batch;
        pool->vram = vram;''', '''        pool->batch = &batch;
        pool->vram = vram;
        pool->texSrc = nullptr;
        if (inPlace && !ownOnly)
        {
            // claude-ownz: the threads read texels as they were before the draw.
            static uint8_t *const copy = static_cast<uint8_t *>(_aligned_malloc(GSMem::MEMORY_SIZE, 64));
            if (!copy)
                return false;
            std::memcpy(copy + static_cast<size_t>(texPages.lo) * kPageSize, vram + static_cast<size_t>(texPages.lo) * kPageSize,
                        static_cast<size_t>(texPages.hi - texPages.lo + 1u) * kPageSize);
            pool->texSrc = copy;
            static std::atomic<uint32_t> shown{0};
            if (std::getenv("PS2X_GS_OWNZ_DEBUG") && shown.fetch_add(1u) % 100u == 0u)
                std::fprintf(stderr, "[gs-ownz] feedback sprite on %u threads (%u so far)\\n", pool->n, shown.load());
        }''')

# Debug (PS2X_GS_OWNZ_DEBUG): why a serial sprite is not drawn on the threads, by source line.
i = s.index('    inline bool drawSerialSpriteParallel(')
j = s.index('\n    }\n', i)
body = s[i:j].replace('return false;', 'return ownzReject(__LINE__);')
s = s[:i] + '''    inline bool ownzReject(int line)
    {
        static const bool on = std::getenv("PS2X_GS_OWNZ_DEBUG") != nullptr;
        if (on)
        {
            static std::atomic<uint32_t> counts[8192];
            const uint32_t c = counts[line & 8191].fetch_add(1u);
            if (c < 3u || (c & (c - 1u)) == 0u)
                std::fprintf(stderr, "[gs-ownz] not on threads: line %d (%u)\\n", line, c + 1u);
        }
        return false;
    }
''' + body + s[j:]

s = sub(s, '''        if ((ctx.test & (1ull << 16)) != 0u)
        {
            const PageSpan zPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, dy0, dy1, dx0, dx1);''', '''        // claude-ownz: depth only matters here when the draw writes it. No depth is written with ZMSK,
        // or when the alpha test never passes and a failing pixel keeps its depth (AFAIL not ZB_ONLY).
        const bool zNeverWritten = !ownzOld() && (ctx.zbuf.zmask ||
                                   ((ctx.test & 1u) != 0u && ((ctx.test >> 1) & 7u) == 0u && ((ctx.test >> 12) & 3u) != 2u));
        if ((ctx.test & (1ull << 16)) != 0u && !zNeverWritten)
        {
            const PageSpan zPages = pageSpan(GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, dy0, dy1, dx0, dx1);''')
(here / 'GS_CPU_BACKEND.cpp').write_text(s, encoding='utf-8')
print('ok')


# Frontend: the same rule when deciding whether a draw reads its own target.
f = (src / 'GS_FRONTEND.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
f = sub(f, '''        static bool samplesOwnTarget(const GSPrimitiveBatch &b)
        {
            if (!b.state.prim.tme)
                return false;
            PagePlan own;
            addToPlan(own, b);
''', '''        static bool samplesOwnTarget(const GSPrimitiveBatch &b)
        {
            if (!b.state.prim.tme)
                return false;
            PagePlan own;
            addToPlan(own, b);
            static const bool ownzOld = []
            {
                const char *v = std::getenv("PS2X_GS_OWNZ_OLD");
                return v && v[0] == '1';
            }();
            const auto &ctx = b.state.context;
            // claude-ownz: only pages the draw writes can change under its texture reads. Depth is not
            // written with ZMSK, or when the alpha test never passes and a failing pixel keeps its depth.
            if (!ownzOld && (ctx.zbuf.zmask ||
                             ((ctx.test & 1u) != 0u && ((ctx.test >> 1) & 7u) == 0u && ((ctx.test >> 12) & 3u) != 2u)))
            {
                own.dirty = {};
                own.dirty32 = {};
                const uint32_t lastRow = static_cast<uint32_t>(std::max<int>(ctx.scissor.y1, 0));
                const uint32_t framePages = bufferPageCount(ctx.frame.psm, ctx.frame.fbw, lastRow);
                markPages(own.dirty, ctx.frame.fbp, framePages);
                if (ctx.frame.psm != GS_PSM_CT24)
                    markPages(own.dirty32, ctx.frame.fbp, framePages);
            }
''')
(here / 'GS_FRONTEND.cpp').write_text(f, encoding='utf-8')
