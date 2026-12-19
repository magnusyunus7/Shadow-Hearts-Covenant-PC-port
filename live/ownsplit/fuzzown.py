# fuzzown.py <n> [seed]: random sprites on, beside and just past their own texture, PS2X_GS_OWN_SPLIT=1 against 0 (final video memory)
import struct,random,subprocess,os,re,sys
N=int(sys.argv[1]); S0=int(sys.argv[2]) if len(sys.argv)>2 else 1; EXE=os.environ.get('NEW','gsbench-ownsplit.exe')
base='../claude-stab/cap-cf-3_1.bin'; H=struct.unpack_from('<III',open(base+'.gif','rb').read(),0); F='fo%d'%S0
open(F+'.bin','wb').write(open(base,'rb').read())
def ad(regs): return struct.pack('<QQ',len(regs)|1<<15|1<<60,14)+b''.join(struct.pack('<QQ',v&(2**64-1),r) for r,v in regs)
def img(b): return struct.pack('<QQ',(len(b)//16)|1<<15|2<<58,0)+b
def make(R):
    out=[]
    def rec(b): out.append(struct.pack('<III',H[0],H[1],len(b))+b)
    def up(dbp,dbw,w,h):
        rec(ad([(0x50,dbp<<32|dbw<<48),(0x51,0),(0x52,w|h<<32),(0x53,0)])); b=R.randbytes(w*h*4)
        for o in range(0,len(b),0x70000): rec(img(b[o:o+0x70000]))
    up(0,8,512,448); up(112*32,8,512,448); up(224*32,8,512,448); up(336*32,8,512,448)
    WID={0:8,112:8,336:R.choice([8,2,4])}
    for n in range(40):
        c=R.randint(0,1); fbp=R.choice([0,112,112,336,336]); fw=WID[fbp]; same=R.random()<.5
        tbw=fw if R.random()<.85 else R.choice([1,2,4,8]); tbp=fbp*32 if same else max(0,(fbp+R.choice([-112,-112,112,-14,14,-8,8,1,-1,R.randrange(-120,120)])))*32+R.choice([0,0,0,0,0,R.randrange(32)])
        tpsm=R.choice([0,0,0,1,1,2]); fpsm=R.choice([0,0,1]); wide=R.choice([64*fw,64*fw,64,128,R.randint(1,64*fw)]); high=R.choice([448,448,128,128,64,R.randint(1,448)])
        tw,th=R.choice([(9,9),(9,9),(7,7),(6,6),(9,8),(8,9)]); x=R.choice([0,0,0,R.randint(0,200)]); y=R.choice([0,0,0,R.randint(0,200)])
        h=R.choice([0,0,8,8,R.randint(0,16)]); sx,sy=(x,y) if R.random()<.8 else (R.randint(0,64),R.randint(0,64)); k=R.choice([1,1,1,1,2,.5])
        u0,v0=sx*16+h,sy*16+h; u1,v1=int(sx*16+wide*k*16)+R.choice([h,h,0,8,-8]),int(sy*16+high*k*16)+R.choice([h,h,0,8,-8])
        if R.random()<.05: u0,u1=u1,u0
        cl=R.choice([0,0,5,5,1,4,2|2<<2|R.randrange(64)<<4|R.randrange(64,512)<<14|R.randrange(64)<<24|R.randrange(64,448)<<34,15|63<<4|63<<24])
        zb=224; sc=(0,R.choice([511,639,R.randint(60,511)]),0,R.choice([447,R.randint(60,447)]))
        ox,oy=1792*16,1824*16; abe=R.randint(0,1)
        regs=[(0x18+c,ox|oy<<32),(0x40+c,sc[0]|sc[1]<<16|sc[2]<<32|sc[3]<<48),(0x4c+c,fbp|fw<<16|fpsm<<24|R.choice([0,0,0,0xff000000,0xffffff])<<32),(0x4e+c,zb|R.choice([1,1,0])<<24|(R.random()<.3)<<32),
              (0x47+c,R.choice([0x51001,0x51001,0x51001,0,0x30000,0x50000,0x53001,0x5100d,0x71001])),(0x42+c,R.choice([0x44,0x46,0x48,0x68|0x40<<32])),(0x3b,0x80<<32|R.choice([0,1<<15])|0x40),(0x49,0),(0x4a+c,0)]
        if R.random()<.8: regs.append((0x3f,0))
        regs+=[(6+c,tbp|tbw<<14|tpsm<<20|tw<<26|th<<30|R.randint(0,1)<<34|R.choice([0,0,0,1])<<35|1<<61),(0x14+c,R.choice([0,0x60,0x60,0x20])),(8+c,cl),
              (0,6|1<<4|abe<<6|1<<8|c<<9),(1,R.choice([0x80808080,0x80808080,R.getrandbits(32)])|0x3f800000<<32),
              (3,max(0,min(16383,u0))|max(0,min(16383,v0))<<16),(5,(ox+x*16)&0xffff|((oy+y*16)&0xffff)<<16|7<<32),
              (3,max(0,min(16383,u1))|max(0,min(16383,v1))<<16),(5,(ox+(x+wide)*16)&0xffff|((oy+(y+high)*16)&0xffff)<<16|R.getrandbits(24)<<32)]
        rec(ad(regs))
    return b''.join(out)
def run(w,on):
    o=subprocess.run([os.path.abspath(EXE),'cpu','../vulkan-prototype/batched/sprite.spv','1',F+'.bin',F+'.gif'],capture_output=True,text=True,env=dict(os.environ,PS2X_GS_WORKERS=str(w),PS2X_GS_OWN_SPLIT=str(on),PS2X_GS_PARSTATS='1')); t=o.stdout+o.stderr
    r=re.search(r'vram=(\w+)',t); s=[int(v) for v in re.findall(r'ownShard=(\d+)',t)][-1:] or [0]; z=[int(v) for v in re.findall(r'serialOwnTarget=(\d+)',t)][-1:] or [0]; return (r[1] if r else 'FAIL%d '%o.returncode+t[-200:]),s[0],z[0]
ok=bad=skip=0; seen=set(); n0=n1=z0=z1=0
for i in range(N):
    open(F+'.gif','wb').write(make(random.Random(S0*100000+i)))
    for w in (3,8):
        a,s0,q0=run(w,0); b,s1,q1=run(w,1); seen.add(a); n0+=s0; n1+=s1; z0+=q0; z1+=q1
        if a==b and 'FAIL' not in b: ok+=1
        elif len({a}|{run(w,0)[0] for _ in range(5)})>1: skip+=1
        else: bad+=1; print('DIFF list',i,'workers',w,a[:60],b[:60],flush=True)
    if bad>10: break
print('same',ok,'different',bad,'old not repeatable',skip,'pictures',len(seen),'| on one thread',z0,'->',z1,', on the helpers',n0,'->',n1)
