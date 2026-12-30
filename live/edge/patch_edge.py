"""patch_edge.py <in> <out>: front end, last step: a sprite whose right edge is the buffer's width does not reach past it: the column of the right edge is not drawn
(GSCpuBackend::DrawSprite: x0 .. x0 + max(1, x1 - x0) - 1). patch_race's margin of one pixel stays for triangles and lines. Without this, full-width effects drawn
with the scissor of a wider screen stopped all drawing threads at every following draw. PS2X_GS_EDGE=0 = with the margin."""
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text(encoding='utf-8')
def sub(x,y):
    global s; assert s.count(x)==1,(s.count(x),x); s=s.replace(x,y)
sub("""        static bool pastWidth(const GSPrimitiveBatch &b)
        {
""","""        static bool edgeOn()
        {
            static const char *const v = std::getenv("PS2X_GS_EDGE");
            return !(v && v[0] == '0');
        }
        static bool pastWidth(const GSPrimitiveBatch &b)
        {
""")
sub("""            const float edge = static_cast<float>(width - 1 + (ctx.xyoffset.ofx >> 4));
""","""            if (b.state.prim.type == GS_PRIM_SPRITE && b.vertexCount >= 2u && edgeOn())
            {
                const float ax = b.vertices[0].x, bx = b.vertices[1].x;
                if (!(std::fabs(ax) < 65536.0f && std::fabs(bx) < 65536.0f))
                    return true;
                const int ofx = static_cast<int>(ctx.xyoffset.ofx >> 4), x0 = static_cast<int>(ax) - ofx, x1 = static_cast<int>(bx) - ofx;
                return std::min(x0, x1) + std::max(1, std::abs(x1 - x0)) > width;
            }
            const float edge = static_cast<float>(width - 1 + (ctx.xyoffset.ofx >> 4));
""")
Path(sys.argv[2]).write_text(s,encoding='utf-8')
