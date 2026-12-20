# fuzzclut.py <n> [seed]: random lists of palette uploads and (repeated) palette loads between textured draws, some of which read or write
# the palette's own page: the cmdpool bench against this one, final video memory
import struct,random,subprocess,os,re,sys
FL=os.environ.get('FLUSH','1')=='1' # a texture flush after every upload and every draw into the palettes' page, as games do
N=int(sys.argv[1]); S0=int(sys.argv[2]) if len(sys.argv)>2 else 1
OLD='../claude-cmdpool/gsbench-cmdpool.exe'; NEW=os.environ.get('NEW','gsbench-lean.exe')
base='../claude-stab/cap-cf-3_1.bin'; H=struct.unpack_from('<III',open(base+'.gif','rb').read(),0); F='fc%d'%S0
open(F+'.bin','wb').write(open(base,'rb').read())
def ad(regs): return struct.pack('<QQ',len(regs)|1<<15|1<<60,14)+b''.join(struct.pack('<QQ',v&(2**64-1),r) for r,v in regs)
def img(b): return struct.pack('<QQ',(len(b)//16)|1<<15|2<<58,0)+b
def make(R):
    out=[]
    def rec(b): out.append(struct.pack('<III',H[0],H[1],len(b))+b)
    def up(dbp,dbw,w,h,psm=0,x=0,y=0):
        rec(ad([(0x50,dbp<<32|dbw<<48|psm<<56),(0x51,x<<32|y<<48),(0x52,w|h<<32),(0x53,0)])); b=R.randbytes(w*h*(2 if psm in(2,10) else 4))
        b+=bytes(-len(b)%16)
        for o in range(0,len(b),0x70000): rec(img(b[o:o+0x70000]))
        if FL: rec(ad([(0x3f,0)]))
    up(0,8,512,448); up(11000,8,512,256)
    page=R.randrange(400,480); pals=[(page*32+R.choice([0,0,4,8,12,16,20,24,28,30,32,40]),R.choice([0,0,0,0,2,10])) for _ in range(R.randint(2,6))]
    ox,oy=1792*16,1824*16; last=None
    for n in range(60):
        r=R.random()
        if r<.22:
            cbp,cpsm=R.choice(pals); up(cbp,1,*R.choice([(16,16),(16,16),(16,16),(8,2),(16,8),(8,16)]),psm=cpsm if R.random()<.9 else 0,x=R.choice([0]*12+[8]),y=R.choice([0]*12+[8]))
        elif r<.26: up(page*32,8,R.choice([64,128]),32)
        elif r<.28: rec(ad([(0x3f,0)]))
        for _ in range(R.randint(1,5)):
            c=R.randint(0,1); cbp,cpsm=last if last and R.random()<.35 else R.choice(pals); last=(cbp,cpsm)
            if R.random()<.12: fbp,fw,x1,y1=page,R.choice([1,2]),63,31         # draws into the palettes' page
            else: fbp,fw,x1,y1=R.choice([0,112]),8,511,447
            tpsm=R.choice([0x13,0x13,0x13,0x14,0x14,0x1b,0x24,0x2c,0]); tbp=page*32 if R.random()<.15 else R.choice([11000,R.randint(10900,11300)])
            tw,th=R.choice([(6,6),(7,7),(8,6),(5,5)]); csa=R.choice([0,0,0,0,1,2,8,15]) if tpsm in(0x14,0x24,0x2c) or R.random()<.2 else 0
            cld=R.choice([1,1,1,1,1,1,0,2,3,4,4,5,5])
            tex=tbp|R.choice([2,8])<<14|tpsm<<20|tw<<26|th<<30|1<<34|1<<35|cbp<<37|cpsm<<51|csa<<56|cld<<61
            regs=[(0x18+c,ox|oy<<32),(0x40+c,0|x1<<16|0<<32|y1<<48),(0x4c+c,fbp|fw<<16),(0x4e+c,224|1<<24|1<<32),(0x47+c,0x30000),(0x42+c,0x44),
                  (0x3b,0x80<<32),(0x49,0),(0x4a+c,0),(6+c,tex)]
            if R.random()<.5: regs.append((6+c,tex))                           # the same load again
            if R.random()<.85:
                regs+=[(0x14+c,R.choice([0,0x60])),(8+c,0),(0,R.choice([6,6,4])|1<<4|1<<8|c<<9)]
                big=R.choice([40,120,400]); X,Y=R.randint(0,x1),R.randint(0,y1)
                for k in range(R.choice([2,2,4,6])):
                    x=max(0,min(2047,X+R.randint(-big,big))); y=max(0,min(2047,Y+R.randint(-big,big)))
                    regs+=[(1,R.getrandbits(32)|0x3f800000<<32),(3,R.randrange(1<<(tw+4))|R.randrange(1<<(th+4))<<16),(5,(ox+x*16)&0xffff|((oy+y*16)&0xffff)<<16)]
            rec(ad(regs))
            if FL and fbp==page: rec(ad([(0x3f,0)]))
    return b''.join(out)
C=[0,0,0]
def run(e,w,**x):
    o=subprocess.run([os.path.abspath(e),'cpu','../vulkan-prototype/batched/sprite.spv','1',F+'.bin',F+'.gif'],capture_output=True,text=True,env=dict(os.environ,PS2X_GS_WORKERS=str(w),PS2X_GS_PARSTATS='1',**x)); t=o.stdout+o.stderr
    m=re.findall(r'clutfwd=(\d+) memo=(\d+) same=(\d+)',t)
    if m and not x:
        for i in range(3): C[i]+=int(m[-1][i])
    k=re.search(r'CHECK: pal',t)
    r=re.search(r'vram=(\w+)',t); return (r[1] if r else 'FAIL%d '%o.returncode+t[-160:])+(' CHECK' if k else '')
ok=bad=skip=chk=0; seen=set()
for i in range(N):
    open(F+'.gif','wb').write(make(random.Random(S0*100000+i)))
    for w in (3,8):
        a=run(OLD,w); seen.add(a); b=run(NEW,w)
        if a!=b:
            o={a}|{run(OLD,w) for _ in range(4)}
            if len(o)>1: skip+=1; continue
        if a==b and 'FAIL' not in b: ok+=1
        else: bad+=1; print('DIFF list',i,'workers',w,a,b,'one thread',run(OLD,1),flush=True)
    if bad>12: break
print('seed',S0,'same',ok,'different',bad,'old not repeatable',skip,'distinct pictures',len(seen),'| palettes from uploads',C[0],'from the table',C[1],'already in use',C[2],flush=True)
