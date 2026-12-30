"""fuzzrow.py <lists> <seed> <new.exe>: random sprite lists, new path on against off (same program; scalar code of the helpers, a single thread)
WIDE=1: also buffers narrower than the draws;
MODE=cpu (default) or amd = with the graphics chip for the new one; K=V,K=V in ENV = its settings; REFMODE for the other; FAV=1 favours states the new path takes"""
import struct,random,subprocess,os,re,sys,time
N,S0,X=int(sys.argv[1]),int(sys.argv[2]),os.path.abspath(sys.argv[3]); W=os.path.dirname(os.path.dirname(os.path.abspath(__file__))); os.chdir(W+'/claude-swboss')
base='../claude-stab/cap-cf-3_1.bin'; H=struct.unpack_from('<III',open(base+'.gif','rb').read(12),0)
def ad(regs): return struct.pack('<QQ',len(regs)|1<<15|1<<60,14)+b''.join(struct.pack('<QQ',v&(2**64-1),r) for r,v in regs)
def make(R):
    out=[]
    def rec(b): out.append(struct.pack('<III',H[0],H[1],len(b))+b)
    for n in range(60):
        c=R.randint(0,1); fb=R.choice([0,0,112,112,336]); fpsm=R.choice([1,1,1,0]); zpsm=R.choice([1,1,0])
        al=R.random()<.6; f=(lambda v:v&~7) if al else (lambda v:v)
        x0,y0=f(R.choice([0,0,R.randint(0,500)])),R.choice([0,0,R.randint(0,440)]); x1,y1=min(512,max(x0+1,f(R.choice([128,129,256,257,384,385,512,R.randint(x0+1,512)])))),R.choice([448,R.randint(y0+1,448)])
        wide=os.environ.get('WIDE') and R.random()<.6; fw=R.choice([2,4,4,6]) if wide else 8
        if wide: y0=R.randint(0,13)*32+R.choice([0,0,R.randint(0,30)]); y1=R.choice([y0|31,R.randint(y0,y0|31)])+1 # one row of pages: a draw never on its own pixels twice
        sc=R.choice([(0,511,0,447)]*3+[(R.randint(0,200),R.randint(200,511),R.randint(0,200),R.randint(200,447))]); ox,oy=R.choice([(1792*16,1824*16),(0,0),(2048*16+8,2048*16+8)])
        tme=R.random()<.65; fst=R.random()<.93; own=R.random()<.12
        tp=fb*32 if own else R.choice([p for p in (0,3584,10752) if p!=fb*32]); tpsm=R.choice([0,1]); tw,th=R.choice([(9,9)]*4+[(10,10),(8,8),(9,8)]); tbw=8
        du=0 if own else R.choice([0]*6+[8,-8,16,1,-3,64]); dv=0 if own else R.choice([0]*5+[1,-1,7,-32]); st=R.choice([(0,0)]*9+[(1,0),(0,-1),(-1,-1)]) if not own else (0,0)
        u0,v0,u1,v1=x0+du,y0+dv,x1+du+st[0],y1+dv+st[1]
        if min(u0,v0,u1,v1)<0: u0,v0,u1,v1=x0,y0,x1,y1
        fr=R.choice([0,0,0,8,15]) # the code drops the fraction
        clamp=R.choice([0,0,5,5,1,4,10|0<<4|511<<14|0<<24|447<<34,10|16<<4|300<<14|8<<24|200<<34,15|0x1f0<<4|3<<14|0x1f0<<24|1<<34])
        test=R.choice([0x30000,0,0x3001,0x33001,0x53001,0x73001,0x3000d,0x51001,0x71001,0x50000,0x70000,0x10000,0x30003,0x53003,0x31001,0x32001,0x3a05b if 0 else 0x3380b,0x34000,0x3c000,0x4801b if 0 else 0x5180f,R.getrandbits(19)])
        alpha=R.choice([0x44,0x44,0x44,0x48,0x42,0x8000000064,0x4000000068,0x4000000062,(R.choice([0,1,2])|R.choice([0,1,2])<<2|R.choice([0,1,2])<<4|R.choice([0,1,2])<<6)|R.getrandbits(8)<<32])
        if os.environ.get('FAV') and tme and not own: # states the new path takes, scaled ones too
            fst=True; k=R.choice(['v2','v','u','uv','id']); clamp=R.choice([0,5]); test=R.choice([0,0x30000,0x33001,0x53001,0x73001,0x50000,0x3001]); alpha=R.choice([0x44,0x48,0x42,0x8000000064])
            if k=='v2': u0,u1,v0,v1=x0,x1,y0//2,y0//2+(y1-y0)//2
            elif k=='v': u0,u1,v0,v1=x0,x1,R.randint(0,100),R.randint(100,448)
            elif k=='u': u0,u1,v0,v1=R.randint(0,100),R.randint(100,512),y0,y1
            elif k=='uv': u0,u1,v0,v1=R.randint(0,100),R.randint(100,512),R.randint(0,100),R.randint(100,448)
            else: u0,u1,v0,v1=x0,x1,y0,y1
        col=R.choice([0x80808080,0x00000000,0x14808080,0x0b000000,0x80ffffff,R.getrandbits(32),R.getrandbits(32),R.getrandbits(24)])
        z0=R.choice([0,0xffffff,0x800000,R.getrandbits(24),0xffffffff if zpsm==0 else 1])
        regs=[(0x18+c,ox|oy<<32),(0x40+c,sc[0]|sc[1]<<16|sc[2]<<32|sc[3]<<48),(0x4c+c,fb|fw<<16|fpsm<<24|R.choice([0]*(99 if os.environ.get('FAV') else 9)+[0xff,R.getrandbits(32)])<<32),(0x4e+c,224|zpsm<<24|(R.random()<.25)<<32),
              (0x47+c,test),(0x42+c,alpha),(0x3b,R.choice([0x80,0,0x40,R.getrandbits(8)])|(R.random()<.3)<<15|0x80<<32),(0x49,R.random()<.1),(0x4a+c,R.random()<.1),
              (6+c,tp|tbw<<14|tpsm<<20|tw<<26|th<<30|R.choice([1,0])<<34|R.choice([0,0,0,0,1,2,3])<<35),(0x14+c,(0 if k in('u','uv') else R.choice([0x60,0])) if os.environ.get('FAV') and tme and not own else R.choice([0x60,0x60,0,1,0x61])),(8+c,clamp),
              (0,6|tme<<4|(R.random()<.05)<<5|(R.random()<.6)<<6|fst<<8|c<<9),(0x3d,R.getrandbits(24))]
        fl=lambda v:struct.unpack('<I',struct.pack('<f',v))[0]
        for (x,y,u,v) in R.choice([((x0,y0,u0,v0),(x1,y1,u1,v1))]*8+[((x1,y0,u1,v0),(x0,y1,u0,v1)),((x1,y1,u1,v1),(x0,y0,u0,v0))]):
            regs.append((1,col|fl(1.0)<<32))
            regs.append((3,(u*16+fr)&0x3fff|((v*16+fr)&0x3fff)<<16) if fst else (2,fl(u/(1<<tw))|fl(v/(1<<th))<<32))
            regs.append((5,((ox+x*16)&0xffff)|((oy+y*16)&0xffff)<<16|z0<<32))
        rec(ad(regs))
    return b''.join(out)
def run(g,w,mode,x):
    while os.path.exists('../claude-stab/QUIET'): time.sleep(3)
    e=open(g+'.err','w'); o=open(g+'.out','w+'); subprocess.run([X,mode,'../vulkan-prototype/batched/sprite.spv','1',g+'.bin',g+'.gif'],stdout=o,stderr=e,env=dict(os.environ,PS2X_GS_BAND_SHIFT='4',PS2X_GS_WORKERS=str(w),**x)); o.seek(0); m=re.search(r'vram=(\w+)',o.read()); return m[1] if m else 'FAIL'
g='tr/fz%d'%S0; same=bad=0; seen=set(); cnt=[0,0,0]; R=random.Random(S0); open(g+'.bin','wb').write(R.randbytes(1<<22))
for i in range(N):
    open(g+'.gif','wb').write(make(random.Random(S0*100000+i)))
    a=run(g,1,os.environ.get('REFMODE','cpu'),dict(PS2X_GS_ROW_SPRITE='0',PS2X_GS_SKIP_NOTHING='0',PS2X_GS_ALIGN='0')); b=run(g,8,os.environ.get('MODE','cpu'),dict(q.split('=') for q in os.environ.get('ENV','').split(',') if q)); seen.add(a)
    m=re.findall(r'(\d+) by the helpers, (\d+) by the graphics chip; (\d+)',open(g+'.err',errors='replace').read()); cnt=[p+int(q) for p,q in zip(cnt,m[-1])] if m else cnt
    if a==b and a!='FAIL': same+=1
    else: bad+=1; print('DIFF list',i,a,b,flush=True)
    if bad>5: break
print('same',same,'different',bad,'distinct pictures',len(seen),'helpers/chip/left out',cnt)
