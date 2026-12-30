"""GS_CPU_BACKEND_upload.cpp -> GS_CPU_BACKEND_queue.cpp: full-screen sprites go to the drawing helpers while drawing is behind, by default (PS2X_GS_ROW_SPRITE=0 = always the graphics chip)."""
from pathlib import Path
h=Path(__file__).resolve().parent; s=(h/'GS_CPU_BACKEND_upload.cpp').read_bytes().decode('utf-8')
for a,b in (("v[0] <= '3' ? v[0] - '0' : 0;","v[0] <= '3' ? v[0] - '0' : 1;"),
            ('"the graphics chip", "the graphics chip, and by the helpers while drawing is behind (PS2X_GS_ROW_SPRITE=1)"','"the graphics chip (PS2X_GS_ROW_SPRITE=0)", "the graphics chip, and by the helpers while drawing is behind (PS2X_GS_ROW_SPRITE=0 = off)"')):
    assert s.count(a)==1,a; s=s.replace(a,b)
(h/'GS_CPU_BACKEND_queue.cpp').write_bytes(s.encode('utf-8'))
