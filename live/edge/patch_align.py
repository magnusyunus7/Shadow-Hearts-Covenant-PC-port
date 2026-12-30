"""patch_align.py <in> <out>: front end: a full-screen copy or blend whose texture rows are its own rows needs no stop of the strips. Strip s draws row y of it
and has drawn row y of the picture it reads. Queued draws are kept apart by the buffers they write. PS2X_GS_ALIGN=0 = every such read is a stop, as before.
Over claude-swring/patch_race.py: row y of a buffer is only its own memory up to the buffer's width; columns past it lie on row y + 32 (or 64), another strip's."""
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
sub("""        void queueDraw(const GSPrimitiveBatch &b, const Footprint *exact = nullptr)
        {
            const Footprint f = exact ? *exact : footprintOf(b);
            const uint64_t fk = frameKeyOf(b), zk = zbufKeyOf(b);
            if (ringOps())
            {
                if (crossesQueued(f) || (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w)))
                    postOp(RingOp::Barrier, Footprint{}, [](PostedRun &) {});
            }
""","""        // claude-swboss
        static bool alignSetting()
        {
            const char *v = std::getenv("PS2X_GS_ALIGN");
            const bool enabled = ringOps() && fastSprites() && !(v && v[0] == '0');
            std::fprintf(stderr, "[gs-row] full-screen copies %s\\n", enabled ? "follow the drawing row by row" : "wait for all drawing (PS2X_GS_ALIGN=0)");
            return enabled;
        }
        static bool alignOn()
        {
            static const bool on = alignSetting();
            return on;
        }
        // Every row of this sprite takes its texels from the same row of a buffer as wide as the frame buffer.
        static bool rowsFollow(const GSPrimitiveBatch &b, bool wide)
        {
            const GSDrawState &st = b.state;
            const auto &ctx = st.context;
            const auto &tex = ctx.tex0;
            if (wide || st.prim.type != GS_PRIM_SPRITE || !st.prim.tme || !st.prim.fst || b.vertexCount < 2u ||
                (tex.psm != GS_PSM_CT32 && tex.psm != GS_PSM_CT24) || (tex.tbp0 & 31u) != 0u || tex.tbw != ctx.frame.fbw || tex.tbw == 0u || st.textureWidth > static_cast<int>(tex.tbw) * 64 || textureLastCol(tex, ctx.clamp) >= tex.tbw * 64u ||
                (ctx.frame.psm != GS_PSM_CT32 && ctx.frame.psm != GS_PSM_CT24) || (ctx.zbuf.psm != GS_PSM_Z32 && ctx.zbuf.psm != GS_PSM_Z24) ||
                ((ctx.tex1 >> 2) & 7u) != 0u || ((ctx.clamp >> 2) & 3u) > 1u)
                return false;
            const GSVertex &p = b.vertices[0], &q = b.vertices[1];
            const int ofy = ctx.xyoffset.ofy >> 4;
            int y0 = static_cast<int>(p.y) - ofy, y1 = static_cast<int>(q.y) - ofy;
            return y1 > y0 && static_cast<int>(p.v >> 4) == y0 && static_cast<int>(q.v >> 4) == y1 && y1 <= st.textureHeight && y1 <= 4094;
        }
        // What such a sprite really touches: the texture is often declared larger than the picture in it, up to the pages of the depth
        // buffer, and depth is neither read nor written. False, and f as it was, when it draws on its own texture.
        static bool followFootprint(const GSPrimitiveBatch &b, Footprint &f)
        {
            const auto &ctx = b.state.context;
            Footprint p;
            const uint32_t last = lastRow(b);
            markPages(p.w, ctx.frame.fbp, targetPageCount(ctx.frame.psm, b, last));
            if (ctx.frame.psm == GS_PSM_CT32)
                markPages(p.w32, ctx.frame.fbp, targetPageCount(ctx.frame.psm, b, last));
            if ((ctx.test & (1ull << 16)) != 0u)
            {
                markPages(p.w, ctx.zbuf.zbp, targetPageCount(ctx.zbuf.psm, b, last));
                markPages(p.w32, ctx.zbuf.zbp, targetPageCount(ctx.zbuf.psm, b, last));
            }
            const int y1 = std::min<int>(static_cast<int>(b.vertices[1].y) - (ctx.xyoffset.ofy >> 4) - 1, ctx.scissor.y1);
            if (y1 < 0)
                return false;
            markPages(p.rFull, ctx.tex0.tbp0 >> 5, bufferPageCount(ctx.tex0.psm, ctx.tex0.tbw, static_cast<uint32_t>(y1)));
            if (overlaps(p.rFull, p.w))
                return false;
            f = p;
            return true;
        }
        struct QueuedWriter // the queued draws into one pair of buffers
        {
            uint64_t frame, zbuf;
            uint32_t last; // lowest row they can reach
            bool wide;     // one of them reaches past the buffer's width, where memory is another row's
            PageMask w;
        };
        struct QueuedReader // queued draws that follow the rows of the buffer at page 'base'
        {
            uint32_t base, width;
            PageMask r;
        };
        std::vector<QueuedWriter> m_qWriters;
        std::vector<QueuedReader> m_qReaders;
        PageMask m_qLoose{}; // pages read in full by all other queued draws
        // Pages r of a buffer at 'base', 'width' pages wide, are written by these draws as rows of that same buffer only.
        static bool sameRows(uint32_t base, uint32_t width, const PageMask &r, uint64_t frame, uint64_t zbuf, uint32_t last)
        {
            if ((frame >> 24) != base || ((frame >> 8) & 0xFFFFu) != width || ((frame & 0xFFu) != GS_PSM_CT32 && (frame & 0xFFu) != GS_PSM_CT24))
                return false;
            PageMask z{};
            markPages(z, static_cast<uint32_t>(zbuf >> 8), bufferPageCount(static_cast<uint32_t>(zbuf & 0xFFu), width, last));
            return !overlaps(z, r);
        }
        static uint32_t lastRow(const GSPrimitiveBatch &b)
        {
            return static_cast<uint32_t>(std::max<int>(b.state.context.scissor.y1, 0));
        }
        void clearQueued()
        {
            m_q = {};
            m_qHasKey = false;
            m_qWriters.clear();
            m_qReaders.clear();
            m_qLoose = {};
        }
        bool drawWaits(const Footprint &f, uint64_t fk, uint64_t zk, bool follows, bool wide, const GSPrimitiveBatch &b) const
        {
            if (overlaps(f.rHigh, m_q.w32) || overlaps(f.w, m_qLoose) || overlaps(f.w32, m_q.rHigh) || (!follows && overlaps(f.rFull, m_q.w)))
                return true;
            for (const QueuedWriter &k : m_qWriters)
                if ((k.frame != fk || k.zbuf != zk || k.wide || wide) && overlaps(f.w, k.w))
                    return true;
            for (const QueuedReader &k : m_qReaders)
                if (overlaps(f.w, k.r) && (wide || !sameRows(k.base, k.width, k.r, fk, zk, lastRow(b))))
                    return true;
            if (follows)
                for (const QueuedWriter &k : m_qWriters)
                    if (overlaps(f.rFull, k.w) && (k.wide || !sameRows(b.state.context.tex0.tbp0 >> 5, b.state.context.tex0.tbw, f.rFull, k.frame, k.zbuf, k.last)))
                        return true;
            return false;
        }
        void noteDraw(const Footprint &f, uint64_t fk, uint64_t zk, bool follows, bool wide, const GSPrimitiveBatch &b)
        {
            if (m_qWriters.empty() || m_qWriters.back().frame != fk || m_qWriters.back().zbuf != zk)
            {
                size_t i = 0;
                while (i < m_qWriters.size() && (m_qWriters[i].frame != fk || m_qWriters[i].zbuf != zk))
                    ++i;
                if (i == m_qWriters.size())
                    m_qWriters.push_back({fk, zk, 0u, false, {}});
                std::swap(m_qWriters[i], m_qWriters.back());
            }
            orInto(m_qWriters.back().w, f.w);
            m_qWriters.back().wide |= wide;
            m_qWriters.back().last = std::max(m_qWriters.back().last, lastRow(b));
            if (!follows)
            {
                orInto(m_qLoose, f.rFull);
                return;
            }
            const uint32_t base = b.state.context.tex0.tbp0 >> 5, width = b.state.context.tex0.tbw;
            for (QueuedReader &k : m_qReaders)
                if (k.base == base && k.width == width)
                {
                    orInto(k.r, f.rFull);
                    return;
                }
            m_qReaders.push_back({base, width, f.rFull});
        }

        void queueDraw(const GSPrimitiveBatch &b, const Footprint *exact = nullptr)
        {
            Footprint f = exact ? *exact : footprintOf(b);
            const uint64_t fk = frameKeyOf(b), zk = zbufKeyOf(b);
            bool follows = false;
            const bool wide = exact ? pastWidth(b) : footEntry(b).wide;
            if (alignOn())
                follows = rowsFollow(b, wide) && followFootprint(b, f);
            if (ringOps())
            {
                if (alignOn() ? drawWaits(f, fk, zk, follows, wide, b) : crossesQueued(f) || (m_qHasKey && (fk != m_qFrameKey || zk != m_qZbufKey) && overlaps(f.w, m_q.w)))
                    postOp(RingOp::Barrier, Footprint{}, [](PostedRun &) {});
                if (alignOn())
                    noteDraw(f, fk, zk, follows, wide, b);
            }
""")
import re
n=s.count("m_q = {};\n")
s,k=re.subn(r"( +)m_q = \{\};\n +m_qHasKey = false;\n(?! +m_qWriters)",r"\1clearQueued();\n",s); print(n,'resets of the queued pages,',k,'replaced')
assert k==n-1
Path(sys.argv[2]).write_text(s,encoding='utf-8')
