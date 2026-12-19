"""ramread.py <pid> <F hex> <out>: copy the 32 MB guest memory out of a running (or stuck) game; only reads."""
import ctypes as C,sys
from ctypes import wintypes as T
pid,F,out=int(sys.argv[1]),int(sys.argv[2],16),sys.argv[3]
K=C.WinDLL('kernel32',use_last_error=True)
class M(C.Structure): _fields_=[('b',C.c_ulonglong),('ab',C.c_ulonglong),('ap',T.DWORD),('pi',T.WORD),('sz',C.c_ulonglong),('st',T.DWORD),('pr',T.DWORD),('ty',T.DWORD)]
K.OpenProcess.restype=T.HANDLE; K.VirtualQueryEx.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(M),C.c_size_t]; K.VirtualQueryEx.restype=C.c_size_t
K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
h=K.OpenProcess(0x410,False,pid); assert h,C.get_last_error()
def rd(a,n):
    b=C.create_string_buffer(n); g=C.c_size_t(); return b.raw[:g.value] if K.ReadProcessMemory(h,a,b,n,C.byref(g)) else b''
a=0; m=M(); hit=[]
while K.VirtualQueryEx(h,a,C.byref(m),C.sizeof(m)):
    if m.st==0x1000 and m.sz>=0x2000000:
        for o in (0,0x10,0x20,0x30,0x40,0x80,0x1000):
            if rd(m.b+o+0x43ff34,4)==F.to_bytes(4,'little'): hit.append(m.b+o)
    a=m.b+m.sz
print('guest memory at',[hex(x) for x in hit]); d=rd(hit[0],0x2000000); open(out,'wb').write(d); print(len(d),'bytes')
