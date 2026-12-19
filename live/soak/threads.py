"""threads.py <pid> [pc offset in the context]: every EE thread of a running or stuck game (state, wait, pc, ra, sp), read from outside."""
import ctypes as C,sys,struct
from ctypes import wintypes as T
pid=int(sys.argv[1]); K=C.WinDLL('kernel32',use_last_error=True)
class M(C.Structure): _fields_=[('b',C.c_ulonglong),('ab',C.c_ulonglong),('ap',T.DWORD),('pi',T.WORD),('sz',C.c_ulonglong),('st',T.DWORD),('pr',T.DWORD),('ty',T.DWORD)]
K.OpenProcess.restype=T.HANDLE; K.VirtualQueryEx.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(M),C.c_size_t]; K.VirtualQueryEx.restype=C.c_size_t
K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
h=K.OpenProcess(0x410,False,pid); assert h,C.get_last_error()
def rd(a,n):
    b=C.create_string_buffer(n); g=C.c_size_t(); K.ReadProcessMemory(h,a,b,n,C.byref(g)); return b.raw[:g.value]
GP=struct.pack('<I',0x4479f0); a=0; m=M(); out=[]
while K.VirtualQueryEx(h,a,C.byref(m),C.sizeof(m)):
    if m.st==0x1000 and m.pr==4 and m.ty==0x20000 and m.sz<0x1800000:
        d=rd(m.b,m.sz); i=d.find(GP)
        while i>=0:
            if i%4==0 and i>=12 and i+400<len(d):
                e,s,z=struct.unpack_from('<3I',d,i-12); at,op,ar,p0,p1=struct.unpack_from('<5I',d,i+4)
                if 0x100000<=e<0x2000000 and 0x100000<=s<0x2000000 and 0<z<=0x200000 and p0<128 and p1<128 and d[i+24]<6: out.append((m.b+i,d[max(0,i-2400):i+160],min(i,2400)))
            i=d.find(GP,i+1)
    a=m.b+m.sz
ST=['RUN','READY','WAIT','WAITSUS','SUSP','DORMANT']; WR=['-','sleep','sema','evflag','vsync','external','mpeg']
seen={}
for addr,d,i in out:
    e,s,z,gp,at,op,ar,p0,p1=struct.unpack_from('<9I',d,i-12); st=d[i+24]
    g=d.rfind(GP,0,i-16)
    while g>=0:   # the context whose stack pointer (register 29) and id fit
        c=g-28*16
        if c>=16:
            tid,=struct.unpack_from('<I',d,c-16); r=[struct.unpack_from('<I',d,c+16*k)[0] for k in range(32)]; pc,=struct.unpack_from('<I',d,c+512)
            if 0<tid<256 and s<=r[29]<=s+z+64 and 0x100000<=pc<0x2000000: break
        g=d.rfind(GP,0,g)
    if g<0: continue
    w=d[i+40:i+96]; sus,wake=struct.unpack_from('<iI',d,i+28)
    seen[(tid,c-i)]=(tid,ST[st],p1,e,pc,r,sus,wake,w,addr)
for tid,st,p,e,pc,r,sus,wake,w,addr in sorted(seen.values(),key=lambda x:x[0]):
    k=next((j for j in range(0,32,4) if 0<w[j]<7),None); why=f'{WR[w[k]]} {w[k+8:k+32].hex(" ",4)}' if st=='WAIT' and k is not None else ''
    print(f'thread {tid:2d} {st:7s} prio {p:3d} entry {e:06x} pc {pc:06x} ra {r[31]:06x} sp {r[29]:07x} v0 {r[2]:x} a0 {r[4]:x} a1 {r[5]:x} s0 {r[16]:x} s1 {r[17]:x} wakeups {wake} {why}')
print(len(seen),'threads')
