"""widelists.py: small lists where a draw reaches past the width of its buffer and another one follows rows (patch_align.py): wide-copy, wide-over, wide-tex, wide-same.
Six slow draws on the rows of the earlier of two draws only, so its strips are late; the later one must not overtake it."""
import os,random
h=os.path.dirname(os.path.abspath(__file__)); os.chdir(h)
src=open('../claude-swring/reachlists.py').read(); exec(src[:src.index("def slow(pg)")]); R=random.Random(7)
def slow(y0,y1): return b''.join(sprite(0,8,511,447,(0,y0,512,y1),T(112,8,0,9,9),0,1,(0,y0,512,y1)) for _ in range(6))
L={k:[] for k in('copy','over','tex','same')}
for k in range(12):
    p=340+k*8; q=p+4; full=lambda a,b,c=0:sprite(b,2,127,63,(0,0,128,64),T(a,2,0,7,6),c,0,(0,0,128,64)) # copy, row on row
    # a draw 192 wide in a buffer 128 wide: columns 128.. of rows 0-31 are columns 0.. of rows 32-63
    wide=sprite(p,2,191,63,(0,0,192,32)); L['copy']+=[slow(0,32),wide,full(p,q)]; L['over']+=[slow(32,64),full(p,q),wide]
    L['same']+=[slow(0,32),wide,sprite(p,2,127,63,(0,32,64,64))]
    # region clamp up to column 191: rows 0-31 read rows 32-63
    L['tex']+=[slow(32,64),sprite(p,2,127,63,(0,32,128,64)),sprite(q,2,127,63,(0,0,128,32),T(p,2,0,7,6),2|2<<2|0<<4|191<<14|0<<24|63<<34,0,(64,0,192,32))]
for k,v in L.items(): open('wide-%s.gif'%k,'wb').write(b''.join(v))
