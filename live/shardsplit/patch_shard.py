# Writes GS_FRONTEND.cpp: claude-gsbattle's frontend (the live one) where a draw that looks like it
# samples its own render target is drawn by the helpers when the texture pages its texture
# coordinates can reach miss the pages it writes.
#
# Play captures (gifpool build, F9 during the battle-start shatter): the screen breaks into about 2000
# small textured triangles per frame. They draw to the frame buffer (page 0) and read the saved screen
# at page 336 as a 1024x1024 16-bit texture (TW=TH=10). That declared texture is 256 pages, which wraps
# past the end of VRAM onto the frame buffer, so every shard counted as "samples its own target" and
# the GS thread drew all of them itself (about 30 ms a frame: 20-36 vblank/s while the effect plays).
# The shards only use texels of the saved screen (v < 448, pages 336..447), far from the frame.
#
# For such a draw (and only those: other draws keep the plain whole-texture footprint), the texture
# footprint is recomputed from the draw's vertices, conservatively:
#   - texel rectangle: bounding box of the vertex UVs (FST) or S/Q, T/Q times the texture size (all
#     Q > 0, so every interior point lies inside it), widened by 2 texels, then CLAMP: clamp and
#     region clamp narrow it, repeat keeps it only when it is already inside the texture; region
#     repeat and mipmapping (TEX1.MXL != 0) give up;
#   - only 32/24/16-bit textures (64-pixel-wide pages): pages of each page row of that rectangle, plus
#     the next page when TBP0 is not page aligned.
# If those pages miss every page the draw writes (frame and, when touched, Z), the draw is queued for
# the helpers with that footprint, so later draws fence against it as usual. Anything else is drawn
# on the GS thread as before.
# PS2X_GS_SHARD_SPLIT=0 = always on the GS thread (old). PS2X_GS_PARSTATS shows ownShard=<count>.
from pathlib import Path

here = Path(__file__).resolve().parent
src = (here.parent / 'claude-gsbattle' / 'GS_FRONTEND.cpp').read_text(encoding='utf-8')
assert 'claude-shardsplit' not in src


def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old[:80], src.count(old))
    src = src.replace(old, new)


sub('''            uint64_t runs = 0, parallelDraws = 0, serialOwnTarget = 0;''',
    '''            uint64_t runs = 0, parallelDraws = 0, serialOwnTarget = 0, ownShard = 0;''')
sub('''                      << " serialOwnTarget=" << m_stats.serialOwnTarget''',
    '''                      << " serialOwnTarget=" << m_stats.serialOwnTarget
                      << " ownShard=" << m_stats.ownShard''')

sub('''        void queueDraw(const GSPrimitiveBatch &b)
        {
            const Footprint f = footprintOf(b);''',
    '''        // claude-shardsplit (see patch_shard.py)
        static bool shardSplitOn()
        {
            static const bool on = []
            {
                const char *v = std::getenv("PS2X_GS_SHARD_SPLIT");
                const bool enabled = !(v && v[0] == '0');
                std::fprintf(stderr, "[gs-shard] draws reading their own target %s\\n",
                             enabled ? "use the helpers when the texels they reach miss the pages they write"
                                     : "always on the GS thread (PS2X_GS_SHARD_SPLIT=0)");
                return enabled;
            }();
            return on;
        }
        // One texture axis: [lo, hi] texels before wrapping -> texels read, or false.
        static bool shardWrapAxis(int lo, int hi, int size, uint32_t mode, int rmin, int rmax, int &o0, int &o1)
        {
            switch (mode)
            {
            case 0u: // repeat
                if (lo < 0 || hi >= size)
                    return false;
                o0 = lo; o1 = hi;
                return true;
            case 1u: // clamp
                o0 = std::clamp(lo, 0, size - 1); o1 = std::clamp(hi, 0, size - 1);
                return true;
            case 2u: // region clamp
                if (rmin > rmax)
                    return false;
                o0 = std::clamp(lo, rmin, rmax); o1 = std::clamp(hi, rmin, rmax);
                return true;
            default:
                return false;
            }
        }
        // Pages the texels of this draw can come from (32/24/16-bit textures), or false.
        static bool shardTexturePages(const GSPrimitiveBatch &b, PageMask &out)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            const auto &tex = ctx.tex0;
            if (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24 && tex.psm != GS_PSM_CT16 && tex.psm != GS_PSM_CT16S)
                return false;
            if (((ctx.tex1 >> 2) & 7u) != 0u)
                return false; // mipmapped
            const uint32_t n = std::min<uint32_t>(b.vertexCount, 3u);
            if (n == 0u)
                return false;
            const int tw = std::max<int>(st.textureWidth, 1), th = std::max<int>(st.textureHeight, 1);
            float u0 = 0, u1 = 0, v0 = 0, v1 = 0;
            for (uint32_t i = 0; i < n; ++i)
            {
                const GSVertex &v = b.vertices[i];
                float u, t;
                if (st.prim.fst)
                {
                    u = static_cast<float>(v.u) / 16.0f;
                    t = static_cast<float>(v.v) / 16.0f;
                }
                else
                {
                    if (!(v.q > 0.0f) || !std::isfinite(v.q))
                        return false;
                    u = v.s / v.q * static_cast<float>(tw);
                    t = v.t / v.q * static_cast<float>(th);
                }
                if (!std::isfinite(u) || !std::isfinite(t) || std::fabs(u) > 1e6f || std::fabs(t) > 1e6f)
                    return false;
                if (i == 0u) { u0 = u1 = u; v0 = v1 = t; }
                else { u0 = std::min(u0, u); u1 = std::max(u1, u); v0 = std::min(v0, t); v1 = std::max(v1, t); }
            }
            const uint64_t clamp = ctx.clamp;
            int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
            if (!shardWrapAxis(static_cast<int>(std::floor(u0)) - 2, static_cast<int>(std::ceil(u1)) + 2, tw,
                               static_cast<uint32_t>(clamp & 3u), static_cast<int>((clamp >> 4) & 0x3FFu),
                               static_cast<int>((clamp >> 14) & 0x3FFu), x0, x1))
                return false;
            if (!shardWrapAxis(static_cast<int>(std::floor(v0)) - 2, static_cast<int>(std::ceil(v1)) + 2, th,
                               static_cast<uint32_t>((clamp >> 2) & 3u), static_cast<int>((clamp >> 24) & 0x3FFu),
                               static_cast<int>((clamp >> 34) & 0x3FFu), y0, y1))
                return false;
            if (x0 < 0 || y0 < 0 || x1 < x0 || y1 < y0)
                return false;
            uint32_t pw = 64u, ph = 32u;
            pageSize(tex.psm, pw, ph);
            const uint32_t pagesWide = (std::max<uint32_t>(tex.tbw, 1u) * 64u) / pw;
            const uint32_t base = static_cast<uint32_t>(tex.tbp0) >> 5;
            const uint32_t spill = (tex.tbp0 & 31u) != 0u ? 1u : 0u;
            const uint32_t cx0 = static_cast<uint32_t>(x0) / pw, cx1 = static_cast<uint32_t>(x1) / pw;
            for (uint32_t py = static_cast<uint32_t>(y0) / ph; py <= static_cast<uint32_t>(y1) / ph; ++py)
                markPages(out, base + py * pagesWide + cx0, cx1 - cx0 + 1u + spill);
            return true;
        }
        // A draw that looked like it samples its own target: its footprint with the texture pages it
        // can really read, if those miss the pages it writes.
        bool shardFootprint(const GSPrimitiveBatch &b, Footprint &f)
        {
            if (!shardSplitOn())
                return false;
            const Footprint &whole = footprintOf(b);
            f = {};
            f.w = whole.w;
            f.w32 = whole.w32;
            if (!shardTexturePages(b, f.rFull))
                return false;
            return !overlaps(f.rFull, f.w);
        }

        void queueDraw(const GSPrimitiveBatch &b, const Footprint *exact = nullptr)
        {
            const Footprint f = exact ? *exact : footprintOf(b);''')

sub('''                            if (ownTargetOf(c.batch))
                            {
                                const Footprint f = footprintOf(c.batch);''',
    '''                            Footprint shard;
                            if (ownTargetOf(c.batch) && shardFootprint(c.batch, shard))
                            {
                                ++m_stats.ownShard;
                                queueDraw(c.batch, &shard);
                            }
                            else if (ownTargetOf(c.batch))
                            {
                                static const bool shardDebug = std::getenv("PS2X_GS_SHARDDEBUG") != nullptr;
                                static int shardShown = 0;
                                if (shardDebug && shardShown < 16)
                                {
                                    ++shardShown;
                                    const auto &x = c.batch.state.context;
                                    std::fprintf(stderr, "[gs-shard] serial prim=%d fst=%d n=%u frame fbp=%u fbw=%u psm=%u zbp=%u zpsm=%u tz=%d tex tbp=%u tbw=%u psm=%u tw=%u th=%u clamp=%llx tex1=%llx",
                                                 int(c.batch.state.prim.type), int(c.batch.state.prim.fst), c.batch.vertexCount, x.frame.fbp, x.frame.fbw,
                                                 unsigned(x.frame.psm), x.zbuf.zbp, unsigned(x.zbuf.psm), int(touchesZ(x)), x.tex0.tbp0, unsigned(x.tex0.tbw),
                                                 unsigned(x.tex0.psm), unsigned(x.tex0.tw), unsigned(x.tex0.th), (unsigned long long)x.clamp, (unsigned long long)x.tex1);
                                    for (uint32_t i = 0; i < c.batch.vertexCount && i < 3u; ++i)
                                        std::fprintf(stderr, " v%u=(%.1f,%.1f uv %.1f,%.1f)", i, c.batch.vertices[i].x, c.batch.vertices[i].y,
                                                     c.batch.vertices[i].u / 16.0, c.batch.vertices[i].v / 16.0);
                                    std::fprintf(stderr, "\\n");
                                }
                                const Footprint f = footprintOf(c.batch);''')

(here / 'GS_FRONTEND.cpp').write_text(src, encoding='utf-8')
print('wrote GS_FRONTEND.cpp (shard split)')
