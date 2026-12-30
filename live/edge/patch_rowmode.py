"""patch_rowmode.py: last step for GS_CPU_BACKEND_row.cpp (after patch_rowsprite and patch_rowscale): the choice between helpers and graphics chip is the front end's
(patch_adapt.py). Sprites that reach the helpers are drawn 8 pixels at a time in every mode but 0."""
from pathlib import Path
import sys
h=Path(__file__).resolve().parent; p=h/'GS_CPU_BACKEND_row.cpp'; s=p.read_text(encoding='utf-8')
def sub(x,y,n=1):
    global s; assert s.count(x)==n,(s.count(x),x); s=s.replace(x,y)
a=s.index("    bool rowSpriteSetting()"); b=s.index("    // The layout relied on: 8 pixels")
s=s[:a]+"""    int rowSpriteSetting() // named functions, no lambdas: those would change the names of the later ones, by which they find their compiler profile
    {
        const char *v = std::getenv("PS2X_GS_ROW_SPRITE");
        const int m = v && v[0] >= '0' && v[0] <= '3' ? v[0] - '0' : 1;
        static const char *const kText[4] = {"the graphics chip (PS2X_GS_ROW_SPRITE=0)", "the graphics chip, and by the helpers while drawing is behind",
                                             "the helpers (PS2X_GS_ROW_SPRITE=2)", "either at random (PS2X_GS_ROW_SPRITE=3)"};
        std::fprintf(stderr, "[gs-row] full-screen sprites are drawn by %s\\n", kText[m]);
        return m;
    }
    int rowSpriteMode()
    {
        static const int mode = rowSpriteSetting();
        return mode;
    }
"""+s[b:]
sub("static const bool on = rowSpriteSetting() && enabled()","static const bool on = rowSpriteMode() != 0 && enabled()")
sub("""    if (fastras::rowSpriteOn()) // claude-swboss
    {
        fastras::RowSprite r;
        if (fastras::rowSprite(batch, r))
            return std::nullopt;
    }
""","")
sub("""// claude-swboss: a sprite that leaves memory""","""// claude-swboss, for the front end: a sprite large enough for the graphics chip that the helpers can draw 8 pixels at a time.
bool ps2x_gsRowSprite(const GSPrimitiveBatch &batch)
{
    const GSVertex &v0 = batch.vertices[0], &v1 = batch.vertices[1];
    if (std::fabs(static_cast<double>(v1.x) - v0.x) * std::fabs(static_cast<double>(v1.y) - v0.y) < 65536.0 || !fastras::rowSpriteOn())
        return false;
    fastras::RowSprite r;
    return fastras::rowSprite(batch, r) && static_cast<uint32_t>(r.x1 - r.x0 + 1) * static_cast<uint32_t>(r.y1 - r.y0 + 1) >= 65536u;
}
int ps2x_gsRowMode()
{
    return fastras::rowSpriteOn() ? fastras::rowSpriteMode() : 0;
}

// claude-swboss: a sprite that leaves memory""")
p.write_text(s,encoding='utf-8')
