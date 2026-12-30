"""GS_FRONTEND_race.cpp from claude-wake/GS_FRONTEND_swarm2.cpp (or argv[1]; argv[2] = output): pages past the width of a buffer.
Column x of row y lies on page base + y/ph * stride + x/pw (PixelStorageTraits::PageId). Columns past the buffer's width therefore continue
on the next row's pages, and those of the last row on pages the front end did not count, so work on them could overtake other work.
PS2X_GS_REACH: 7 = all (default), 0 = as before; 1 = uploads, 2 = frame and depth buffers, 4 = textures with region clamp or repeat and CSM2 palettes."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; src=Path(sys.argv[1]) if len(sys.argv)>1 else h.parent/'claude-wake'/'GS_FRONTEND_swarm2.cpp'; s=src.read_text(encoding='utf-8')
def sub(a,b,n=1):
    global s; assert s.count(a)==n,(s.count(a),a); s=s.replace(a,b)
sub("""        // Non-zero if this draw must not join the current run:
        // 1 = its render target overlaps memory drawn in the run, 2 = its texture does.
""","""        // claude-swring: pages up to column lastCol of row lastRow. Columns past the buffer's width go on in the next row's
        // pages (PixelStorageTraits::PageId), so the last row can end after the pages bufferPageCount knows.
        static int reachOn()
        {
            static const int on = []
            {
                const char *v = std::getenv("PS2X_GS_REACH");
                const int mode = v && v[0] >= '0' && v[0] <= '7' ? v[0] - '0' : 7;
                std::fprintf(stderr, "[gs-reach] pages past the width of a buffer are %s\\n",
                             mode ? "waited for too (PS2X_GS_REACH=0 = as before)" : "left out (PS2X_GS_REACH=0)");
                return mode;
            }();
            return on;
        }
        static uint32_t reachPageCount(int part, uint32_t psm, uint32_t bw, uint32_t lastCol, uint32_t lastRow)
        {
            const uint32_t pages = bufferPageCount(psm, bw, lastRow);
            uint32_t pw = 64u, ph = 32u;
            pageSize(psm, pw, ph);
            const uint32_t reach = (lastRow / ph) * ((std::max<uint32_t>(bw, 1u) * 64u) / pw) + lastCol / pw + 1u;
            if (reach <= pages || (reachOn() & part) == 0)
                return pages;
            return reach;
        }
        // Can the draw reach columns past the width of its frame buffer? Games draw small pictures with the scissor of the whole
        // screen, so the corners decide (with one pixel of margin).
        static bool pastWidth(const GSPrimitiveBatch &b)
        {
            const auto &ctx = b.state.context;
            const int width = static_cast<int>(std::max<uint32_t>(ctx.frame.fbw, 1u)) * 64;
            if (ctx.scissor.x1 < width || (reachOn() & 2) == 0)
                return false;
            const float edge = static_cast<float>(width - 1 + (ctx.xyoffset.ofx >> 4));
            for (uint32_t i = 0; i < b.vertexCount && i < b.vertices.size(); ++i)
                if (!(b.vertices[i].x < edge))
                    return true;
            return false;
        }
        static uint32_t targetPageCount(uint32_t psm, const GSPrimitiveBatch &b, uint32_t lastRow)
        {
            const auto &ctx = b.state.context;
            return pastWidth(b) ? reachPageCount(2, psm, ctx.frame.fbw, static_cast<uint32_t>(ctx.scissor.x1), lastRow)
                                : bufferPageCount(psm, ctx.frame.fbw, lastRow);
        }
        // The last texel column wrapping can reach.
        static uint32_t textureLastCol(const GSTex0Reg &tex, uint64_t clamp)
        {
            const uint32_t last = (1u << std::min<uint32_t>(tex.tw, 10u)) - 1u, wrapU = static_cast<uint32_t>(clamp & 3u);
            const uint32_t minU = static_cast<uint32_t>((clamp >> 4) & 0x3FFu), maxU = static_cast<uint32_t>((clamp >> 14) & 0x3FFu);
            return wrapU == 2u ? std::max(last, maxU) : wrapU == 3u ? std::max(last, minU | maxU) : last;
        }

        // Non-zero if this draw must not join the current run:
        // 1 = its render target overlaps memory drawn in the run, 2 = its texture does.
""")
sub("bufferPageCount(ctx.frame.psm, ctx.frame.fbw, lastRow)","targetPageCount(ctx.frame.psm, b, lastRow)",3)
sub("bufferPageCount(ctx.zbuf.psm, ctx.frame.fbw, lastRow)","targetPageCount(ctx.zbuf.psm, b, lastRow)",2)
sub("const uint32_t count = bufferPageCount(tex.psm, bw, height - 1u) + 1u;","const uint32_t count = reachPageCount(4, tex.psm, bw, textureLastCol(tex, clamp), height - 1u) + 1u;")
sub("            count = bufferPageCount(tex.psm, bw, height - 1u) + 1u;","            count = reachPageCount(4, tex.psm, bw, textureLastCol(tex, clamp), height - 1u) + 1u;")
sub("bufferPageCount(c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cov) + 1u",
    "reachPageCount(4, c.tex0.cpsm, std::max<uint32_t>(c.texclut.cbw, 1u), c.texclut.cou * 16u + 255u, c.texclut.cov) + 1u",2)
sub("""            for (uint32_t py = y0 / ph; py <= y1 / ph; ++py)
            {
                const uint32_t rowPage = basePage + py * pagesWide;
""","""            // claude-swring: the pages exactly as the upload goes through them, also past the buffer's width, and for T8 and T4
            // with an odd width, whose rows are only (DBW*64)/128 pages apart.
            if ((reachOn() & 1) != 0 && (x1 >= widthPx || widthPx % pw != 0u))
                for (uint32_t py = y0 / ph; py <= y1 / ph; ++py)
                    mark(basePage + py * (widthPx / pw) + x0 / pw, x1 / pw - x0 / pw + 1u + spill);
            for (uint32_t py = y0 / ph; py <= y1 / ph; ++py)
            {
                const uint32_t rowPage = basePage + py * pagesWide;
""")
sub("""            const bool tme = b.state.prim.tme;
            if (!footCacheEnabled() || !m_foot.valid || m_foot.tme != tme ||
""","""            const bool tme = b.state.prim.tme;
            const bool wide = pastWidth(b); // claude-swring
            if (!footCacheEnabled() || !m_foot.valid || m_foot.tme != tme || m_foot.wide != wide ||
""")
sub("""                m_foot.tme = tme;
""","""                m_foot.tme = tme;
                m_foot.wide = wide;
""")
sub("""        FootCache m_foot;
""","""        FootCache m_foot{};
""")
i=s.index("struct FootCache"); j=s.index("{",i)+1; s=s[:j]+"\n            bool wide = false; // claude-swring: pastWidth()"+s[j:]
out=Path(sys.argv[2]) if len(sys.argv)>2 else h/'GS_FRONTEND_race.cpp'; out.write_text(s,encoding='utf-8')
