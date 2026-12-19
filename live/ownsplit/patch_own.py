# patch_own.py: claude-clutring's GS_FRONTEND.cpp -> this folder's. Sprites that looked like they read their own target are
# drawn by all threads when the texels their pixels really take (the drawing code's own sums) are not written by the draw,
# or when every pixel takes only the texel at its own place. PS2X_GS_OWN_SPLIT=0 = as before.
from pathlib import Path
here = Path(__file__).resolve().parent
t = (here.parent / 'claude-clutring' / 'GS_FRONTEND.cpp').read_bytes().decode('utf-8')
nl = '\r\n' if '\r\n' in t else '\n'
t = t.replace('\r\n', '\n')
def rep(a, b, n=1):
    global t
    assert t.count(a) == n, (t.count(a), a[:90])
    t = t.replace(a, b)
rep('''        // Pages the texels of this draw can come from (32/24/16-bit textures), or false.
''', '''        // claude-ownsplit
        static bool ownSplitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_OWN_SPLIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-ownsplit] sprites beside or exactly on their own texture %s\\n",
                             enabled ? "use the helpers" : "as before (PS2X_GS_OWN_SPLIT=0)");
                return enabled;
            }();
            return on;
        }
        struct SpriteTexels
        {
            int u0 = INT_MAX, u1 = -1, v0 = INT_MAX, v1 = -1; // texels taken with any weight
            bool own = true;                                  // pixel (x, y) takes texel (x, y) alone
        };
        // The texels an fst sprite takes: the sums of fastras::drawSpriteFast (tapOf) for every column and row. False = not known.
        static bool spriteTexels(const GSPrimitiveBatch &b, SpriteTexels &r)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            if (b.vertexCount < 2u || st.prim.type != GS_PRIM_SPRITE || !st.prim.fst || !st.prim.tme)
                return false;
            const GSVertex &a = b.vertices[0], &c = b.vertices[1];
            const int ofx = ctx.xyoffset.ofx >> 4, ofy = ctx.xyoffset.ofy >> 4;
            int x0 = static_cast<int>(a.x) - ofx, y0 = static_cast<int>(a.y) - ofy;
            int x1 = static_cast<int>(c.x) - ofx, y1 = static_cast<int>(c.y) - ofy;
            if (x0 > x1)
                std::swap(x0, x1);
            if (y0 > y1)
                std::swap(y0, y1);
            const int spanX = std::max(1, x1 - x0), spanY = std::max(1, y1 - y0);
            const int ux1 = x0 + spanX - 1, uy1 = y0 + spanY - 1;
            const int sx0 = ctx.scissor.x0, sx1 = ctx.scissor.x1, sy0 = ctx.scissor.y0, sy1 = ctx.scissor.y1;
            if (ux1 < sx0 || x0 > sx1 || uy1 < sy0 || y0 > sy1 || sx0 < 0 || sy0 < 0 || sx1 > 4095 || sy1 > 4095)
                return false;
            const bool linear = st.linearFilter;
            const uint64_t clamp = ctx.clamp;
            const auto axis = [linear, &r](int first, int last, int from, int span, int t0, int t1, int size, uint32_t mode,
                                           int rmin, int rmax, int &lo, int &hi) -> bool
            {
                const float a0 = static_cast<float>(t0), a1 = static_cast<float>(t1), spanF = static_cast<float>(span);
                const auto take = [&](int i) -> int
                {
                    int o0, o1;
                    if (!shardWrapAxis(i, i, size, mode, rmin, rmax, o0, o1))
                        return -1;
                    lo = std::min(lo, o0);
                    hi = std::max(hi, o0);
                    return o0;
                };
                for (int p = first; p <= last; ++p)
                {
                    const float t = (static_cast<float>(p - from) + 0.5f) / spanF;
                    const float texF = a0 + (a1 - a0) * t;
                    const int fixed = static_cast<int>((texF * 16.0f) + 0.5f);
                    const float texS = static_cast<float>(static_cast<uint16_t>(std::clamp(fixed, 0, 0xFFFF))) / 16.0f;
                    const float sf = texS - 0.5f;
                    const int i0 = linear ? static_cast<int>(std::floor(sf)) : static_cast<int>(texS);
                    const int at = take(i0);
                    if (at < 0)
                        return false;
                    const bool second = linear && sf != static_cast<float>(i0); // a second texel of weight 0 does not count
                    if (second && take(i0 + 1) < 0)
                        return false;
                    r.own = r.own && at == p && !second;
                }
                return true;
            };
            return axis(std::clamp(x0, sx0, sx1), std::clamp(ux1, sx0, sx1), x0, spanX, a.u >> 4, c.u >> 4, st.textureWidth,
                        static_cast<uint32_t>(clamp & 3u), static_cast<int>((clamp >> 4) & 0x3FFu), static_cast<int>((clamp >> 14) & 0x3FFu), r.u0, r.u1) &&
                   axis(std::clamp(y0, sy0, sy1), std::clamp(uy1, sy0, sy1), y0, spanY, a.v >> 4, c.v >> 4, st.textureHeight,
                        static_cast<uint32_t>((clamp >> 2) & 3u), static_cast<int>((clamp >> 24) & 0x3FFu), static_cast<int>((clamp >> 34) & 0x3FFu), r.v0, r.v1);
        }
        // A sprite on its own texture, every pixel reading only itself: rows stay apart, so the strips may draw it. A pixel's
        // row is also the strip of every earlier draw to it in this frame buffer, so it needs no wait for them either.
        static bool ownPixelsOnly(const GSPrimitiveBatch &b)
        {
            if (!ownSplitOn())
                return false;
            const auto &ctx = b.state.context;
            const auto &tex = ctx.tex0;
            if ((tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || (ctx.frame.psm != GS_PSM_CT32 && ctx.frame.psm != GS_PSM_CT24) ||
                (ctx.zbuf.psm != GS_PSM_Z32 && ctx.zbuf.psm != GS_PSM_Z24) || ((ctx.tex1 >> 2) & 7u) != 0u || !fastSprites())
                return false;
            if (tex.tbp0 != static_cast<uint32_t>(ctx.frame.fbp) * 32u || tex.tbw != std::max<uint32_t>(ctx.frame.fbw, 1u))
                return false;
            // Depth must not be written, so that it cannot land on the texels.
            if (!ctx.zbuf.zmask && !((ctx.test & 1u) != 0u && ((ctx.test >> 1) & 7u) == 0u && ((ctx.test >> 12) & 3u) != 2u))
                return false;
            SpriteTexels r;
            return spriteTexels(b, r) && r.own;
        }
        static bool fastSprites() // the drawing code that reads texels straight from memory (fastras::enabled())
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_FASTRAST");
                return !(v && v[0] == '0');
            }();
            return on;
        }
        // Pages the texels of this draw can come from (32/24/16-bit textures), or false.
''')
rep('''            int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            if (!shardWrapAxis(static_cast<int>(std::floor(u0)) - 2''', '''            int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            SpriteTexels exact;
            if (ownSplitOn() && spriteTexels(b, exact))
            {
                x0 = exact.u0; x1 = exact.u1; y0 = exact.v0; y1 = exact.v1;
            }
            else if (!shardWrapAxis(static_cast<int>(std::floor(u0)) - 2''')
rep('''                               static_cast<int>((clamp >> 14) & 0x3FFu), x0, x1))
                return false;
            if (!shardWrapAxis(''', '''                               static_cast<int>((clamp >> 14) & 0x3FFu), x0, x1) ||
                !shardWrapAxis(''')
rep('''                                queueDraw(c.batch, &shard);
                            }
''', '''                                queueDraw(c.batch, &shard);
                            }
                            else if (ownTargetOf(c.batch) && ownPixelsOnly(c.batch))
                            {
                                const Footprint &whole = footprintOf(c.batch);
                                shard = {};
                                shard.w = whole.w;
                                shard.w32 = whole.w32;
                                ++m_stats.ownShard;
                                queueDraw(c.batch, &shard);
                            }
''')
if '#include <climits>' not in t:
    i = t.index('#include'); t = t[:i] + '#include <climits>\n' + t[i:]
(here / 'GS_FRONTEND.cpp').write_bytes(t.replace('\n', nl).encode('utf-8'))
