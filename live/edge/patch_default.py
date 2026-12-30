"""patch_default.py <front in> <front out> <cpu in> <cpu out>: over patch_adapt and patch_rowmode: full-screen sprites stay on the graphics chip unless
PS2X_GS_ROW_SPRITE=1, 2 or 3 asks for the helpers: in a real battle (save 20) they made the game slower. And copies only follow the drawing row by row
(PS2X_GS_ALIGN) when draws past a buffer's width are known (PS2X_GS_REACH)."""
from pathlib import Path
import sys
def edit(i,o,pairs):
    s=Path(i).read_text(encoding='utf-8')
    for x,y in pairs: assert s.count(x)==1,(s.count(x),x); s=s.replace(x,y)
    Path(o).write_text(s,encoding='utf-8')
edit(sys.argv[1],sys.argv[2],[('const bool enabled = ringOps() && fastSprites() && !(v && v[0] == \'0\');','const bool enabled = ringOps() && fastSprites() && (reachOn() & 2) != 0 && !(v && v[0] == \'0\');')])
edit(sys.argv[3],sys.argv[4],[("v[0] <= '3' ? v[0] - '0' : 1;","v[0] <= '3' ? v[0] - '0' : 0;"),
 ('"the graphics chip (PS2X_GS_ROW_SPRITE=0)", "the graphics chip, and by the helpers while drawing is behind"','"the graphics chip", "the graphics chip, and by the helpers while drawing is behind (PS2X_GS_ROW_SPRITE=1)"')])
