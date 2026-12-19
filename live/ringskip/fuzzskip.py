# fuzzskip.py <n> [seed]: claude-boss's fuzzring.py with low-alpha palettes and textures of few colours (SMALL=1: small triangles, the general row), ring build vs this one
import struct,random,subprocess,os,re,sys
N=int(sys.argv[1]); S0=int(sys.argv[2]) if len(sys.argv)>2 else 1
base='../claude-stab/cap-cf-3_1.bin'; H=struct.unpack_from('<III',open(base+'.gif','rb').read(),0)
open('fuzz.bin','wb').write(open(base,'rb').read())
def ad(regs): return struct.pack('<QQ',len(regs)|1<<15|1<<60,14)+b''.join(struct.pack('<QQ',v&(2**64-1),r) for r,v in regs)
def img(b): return struct.pack('<QQ',(len(b)//16)|1<<15|2<<58,0)+b
RINGS=[]; LEFT=[]; HARD=bool(os.environ.get('HARD')) # HARD=1: extreme Q and T
def make(R):
    out=[]
    def rec(b): out.append(struct.pack('<III',H[0],H[1],len(b))+b)
    def up(dbp,dbw,w,h,f=None): rec(ad([(0x50,dbp<<32|dbw<<48),(0x51,0),(0x52,w|h<<32),(0x53,0)])); b=R.randbytes(w*h*4); b=f(b) if f else b; [rec(img(b[o:o+0x70000])) for o in range(0,len(b),0x70000)]
    def low(b):
        b=bytearray(b); p=R.choice([0,.5,.9,1,1]); m=R.choice([1,2,3,16])
        for i in range(3,len(b),4):
            if R.random()<p: b[i]=R.randrange(m)
        return bytes(b)
    def few(b):
        k=R.choice([0x00,0x11,0x33,0x77,0xff]); t=bytes(i&k for i in range(256)); b=bytearray(b); b[3::4]=b[3::4].translate(t); return bytes(b)
    fl=lambda v:struct.unpack('<I',struct.pack('<f',v))[0]
    up(0,8,512,448); up(0,8,512,448) if R.random()<.5 else None; up(224*32,8,512,448); up(11000,8,512,256,few)
    for n in range(14):
        if n%3==0: cbp=R.randrange(14000,16000); up(cbp,1,16,16,low)
        c=R.randint(0,1); fw=8; x0=R.choice([0,0,R.randint(0,200)]); y0=R.choice([0,0,R.randint(0,200)]); sc=(x0,R.choice([511,R.randint(x0,511)]),y0,R.choice([447,R.randint(y0,447)])); ox,oy=1792*16,1824*16
        tw,th=R.choice([(6,6),(6,6),(7,7),(5,5),(3,3),(6,5),(5,7),(8,6),(4,8)]); tbw=R.choice([1,2,8]) if tw<=6 else R.choice([2,4,8]); tbp=R.choice([0,0,11000,11000,R.randint(10900,11300)]); tpsm=R.choice([0x2c,0x2c,0x24])
        fst=R.random()<.3; iip=R.randint(0,1)
        regs=[(0x18+c,ox|oy<<32),(0x40+c,sc[0]|sc[1]<<16|sc[2]<<32|sc[3]<<48),(0x4c+c,R.choice([0,112])|fw<<16|1<<24),(0x4e+c,224|R.choice([1,1,1,0])<<24|(R.random()<.2)<<32),
              (0x47+c,R.choice([0x73001,0x73001,0x33701,0x53001,0x71001,0x70003,0x50000,0x30000,0x30003,0x33001,R.getrandbits(19)])),(0x42+c,R.choice([0x44,0x44,0x48,0x42,0x8000000068,(R.choice([0,1,2])|R.choice([0,1,2])<<2|R.choice([0,1,2])<<4|R.choice([0,1,2])<<6)|R.getrandbits(8)<<32])),
              (0x3b,0x80<<32),(0x49,0),(0x4a+c,0),
              (6+c,tbp|tbw<<14|tpsm<<20|tw<<26|th<<30|R.choice([1,1,0])<<34|R.choice([0,0,0,0,0,1])<<35|cbp<<37|R.choice([0,0,3])<<56|1<<61),(0x14+c,R.choice([0x60,0x60,0x60,0x20])),(8+c,R.choice([0,0,5,5,1,4,R.getrandbits(4)|3<<4|40<<14|3<<24|40<<34])),
              (0,R.choice([3,4,4,5])|iip<<3|1<<4|1<<6|fst<<8|c<<9)]
        cx,cy=R.randint(0,511*16),R.randint(0,447*16); sz=R.choice([150,400,700,1500] if os.environ.get('SMALL') else [700,3000,6000,9000]); mv=R.choice([.02,.1,.3,1,-.2,-1,4,40,-300]) if HARD else R.choice([.02,.1,.3,1,-.2]); bz=R.choice([None,0,0xffffff,R.getrandbits(24)]); qv=1 if HARD else R.choice([0,0,1])
        for _ in range(R.randint(3,6)):
            x=cx+R.randint(-sz,sz); y=cy+R.randint(-sz,sz); q=(R.choice([R.uniform(.2,3),R.uniform(1e-3,.05),1e-5,1e-6,5e-7,1e-7,R.uniform(5,400)]) if HARD else R.uniform(.2,3)) if qv else 1.0; Z=R.getrandbits(24) if bz is None else bz
            regs.append((1,R.getrandbits(32)|fl(q)<<32))
            if fst: regs.append((3,max(0,min(16383,int(x*abs(mv))))|max(0,min(16383,int(y*abs(mv))))<<16))
            else: regs.append((2,fl(x*mv/16/(1<<tw)*q)|fl(y*mv/16/(1<<th)*q)<<32))
            regs.append((5,((ox+x)&0xffff)|((oy+y)&0xffff)<<16|Z<<32))
        rec(ad(regs))
    return b''.join(out)
def run(e,w,**x):
    o=subprocess.run([os.path.abspath(e),'cpu','../vulkan-prototype/batched/sprite.spv','1','fuzz.bin','fuzz'+str(S0)+'.gif'],capture_output=True,text=True,env=dict(os.environ,PS2X_GS_WORKERS=str(w),**x)); t=o.stdout+o.stderr
    LEFT.append(max([0]+[int(v) for v in re.findall(r'(\d+) left out',t)])); RINGS.append(max([0]+[int(v) for v in re.findall(r'\[gs-ring\] (\d+) tri',t)])); r=re.search(r'vram=(\w+)',t); return r[1] if r else 'FAIL%d '%o.returncode+t[-160:]
ok=bad=skip=0; seen=set(); rings=0
OLD='../claude-boss/gsbench-ring.exe'; NEW=os.environ.get('NEW','gsbench-ringskip.exe')
for i in range(N):
    open('fuzz'+str(S0)+'.gif','wb').write(make(random.Random(S0*100000+i)))
    for w in (3,8):
        a=run(OLD,w); seen.add(a); b=run(NEW,w,PS2X_GS_SIMD_STATS='1')
        if a!=b and len({a}|{run(OLD,w) for _ in range(4)})>1: skip+=1; continue
        if a==b and 'FAIL' not in b: ok+=1
        else: bad+=1; print('DIFF list',i,'workers',w,a,b,flush=True)
        rings+=RINGS[-1]
    if bad>12: break
print('same',ok,'different',bad,'old not repeatable',skip,'distinct pictures',len(seen),'| new-path triangles at least',rings)
print('lists that left pixels out',sum(1 for v in LEFT if v),'of',len(LEFT),', groups at least',sum(LEFT))
