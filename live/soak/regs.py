"""regs.py <pid> <lowest pc hex> <highest pc hex>: every register context of a running or stuck game whose pc lies in that range, read from outside."""
import ctypes as C,sys,struct
from ctypes import wintypes as T
pid,lo,hi=int(sys.argv[1]),int(sys.argv[2],16),int(sys.argv[3],16); K=C.WinDLL('kernel32',use_last_error=True)
class M(C.Structure): _fields_=[('b',C.c_ulonglong),('ab',C.c_ulonglong),('ap',T.DWORD),('pi',T.WORD),('sz',C.c_ulonglong),('st',T.DWORD),('pr',T.DWORD),('ty',T.DWORD)]
K.OpenProcess.restype=T.HANDLE; K.VirtualQueryEx.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(M),C.c_size_t]; K.VirtualQueryEx.restype=C.c_size_t
K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
h=K.OpenProcess(0x410,False,pid); assert h,C.get_last_error()
def rd(a,n):
    b=C.create_string_buffer(n); g=C.c_size_t(); K.ReadProcessMemory(h,a,b,n,C.byref(g)); return b.raw[:g.value]
GP=struct.pack('<I',0x4479f0); a=0; m=M(); N='zr at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra'.split()
while K.VirtualQueryEx(h,a,C.byref(m),C.sizeof(m)):
    if m.st==0x1000 and m.pr==4 and m.sz<0x10000000:
        d=rd(m.b,m.sz); i=d.find(GP)
        while i>=0:
            c=i-28*16
            if i%4==0 and c>=0 and c+516<=len(d):
                pc,=struct.unpack_from('<I',d,c+512); r=[struct.unpack_from('<Q',d,c+16*k)[0] for k in range(32)]
                if lo<=pc<hi and r[0]==0 and 0x100000<=r[29]<0x2000000: print(f'context {m.b+c:x} pc {pc:x}\n   '+' '.join(f'{n}={v:x}' for n,v in zip(N,r)))
            i=d.find(GP,i+1)
    a=m.b+m.sz
