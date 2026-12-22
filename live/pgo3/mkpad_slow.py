# mkpad.py <seed> <seconds> <out>: load the newest save, then random play for about <seconds>.
import random,sys
seed,secs,out=int(sys.argv[1]),int(sys.argv[2]),sys.argv[3]
r=random.Random(seed)
L=['# slow soak seed %d'%seed,'wait 125000','repeat 3 start 1000 6000','cross 1000 14000','cross 1000 14000','up 1000 5000','cross 1000 60000','cross 1000 40000']
t=0; main=0; left=0; step=0
roam=len(sys.argv)>4
ring=['up','up+right','right','down+right','down','down+left','left','up+left']
dirs=['up','down','left','right','up+left','up+right','down+left','down+right']
while t<secs*1000:
    x=r.random()
    if roam:   # mostly walking: menus are left at once
        step+=1
        if step%10==0: L.append('repeat 5 circle 100 400'); t+=2500
        x=0.3 if x<0.64 else 0.6 if x<0.87 else 0.8 if x<0.90 else 0.88 if x<0.905 else 0.92 if x<0.95 else 0.96 if x<0.955 else 0.98
    if x<0.55:
        # keeps going one way for a while (turning a little at walls), then picks another
        if left<=0: main=r.randrange(8); left=r.randint(4,14)
        left-=1; h,g,b=r.randint(600,4000),0,ring[(main+r.choice([0,0,0,0,1,-1,2,-2]))%8]
    elif x<0.78:
        n=r.randint(1,6)
        for _ in range(n): L.append('cross 100 %d'%r.randint(120,900))
        t+=n*600; continue
    elif x<0.86: h,g,b=100,r.randint(200,800),'circle'
    elif x<0.90: h,g,b=100,r.randint(800,2500),'triangle'
    elif x<0.94: h,g,b=100,r.randint(200,900),r.choice(['square','l1','r1','l2','r2','l3','r3'])
    elif x<0.97: h,g,b=100,r.randint(400,1500),r.choice(['start','select'])
    else: h,g,b=0,r.randint(1000,4000),None
    L.append('%s %d %d'%(b,h,g) if b else 'wait %d'%g); t+=h+g
    if b=='start': L.append('start 120 900'); t+=1000   # unpause again
    if b=='triangle':                                   # poke around the menu, then leave it
        for _ in range(0 if roam else r.randint(0,10)): L.append('%s 100 %d'%(r.choice(['up','down','down','left','right','cross','cross']),r.randint(200,600))); t+=500
        L.append('repeat 6 circle 100 450'); t+=3300

import re
def slow(l):
    m=re.fullmatch(r'(repeat \d+ )?(\S+) (\d+)( \d+)?',l)
    if not m or l.startswith('#'): return l
    a=int(m[3])*(3 if m[4] else 1); b=int(m[4])*2 if m[4] else None
    return (m[1] or '')+m[2]+' %d'%(max(a,450) if m[4] and int(m[3]) else a)+('' if b is None else ' %d'%b)
L=L[:8]+[slow(l) for l in L[8:]]
open(out,'w').write('\n'.join(L)+'\n')
