"""iopram.py <pid> <out>: copy the 2 MB of IOP memory out of a running or stuck game (found by the file module's code); only reads."""
import ctypes as C,sys,struct
from ctypes import wintypes as T
K=C.WinDLL('kernel32',use_last_error=True)
class M(C.Structure): _fields_=[('b',C.c_ulonglong),('ab',C.c_ulonglong),('ap',T.DWORD),('pi',T.WORD),('sz',C.c_ulonglong),('st',T.DWORD),('pr',T.DWORD),('ty',T.DWORD)]
K.OpenProcess.restype=T.HANDLE; K.VirtualQueryEx.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(M),C.c_size_t]; K.VirtualQueryEx.restype=C.c_size_t
K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
h=K.OpenProcess(0x410,False,int(sys.argv[1])); assert h
def rd(a,n):
    b=C.create_string_buffer(n); g=C.c_size_t(); K.ReadProcessMemory(h,a,b,n,C.byref(g)); return b.raw[:g.value]
sig=struct.pack('<6I',0x27BDFFE8,0xAFBF0014,0xAFB00010,0xAFA40018,0x0C000000|(0x45EEC>>2),0)  # FIO 0x46e40
a=0; m=M(); hit=[]
while K.VirtualQueryEx(h,a,C.byref(m),C.sizeof(m)):
    if m.st==0x1000 and m.pr==4 and 0x200000<=m.sz<0x8000000:
        d=rd(m.b,m.sz); i=d.find(sig)
        while i>=0:
            if i>=0x46e40 and len(d)-i>=0x200000-0x46e40: hit.append(m.b+i-0x46e40)
            i=d.find(sig,i+4)
    a=m.b+m.sz
print('IOP memory at',[hex(x) for x in hit]); open(sys.argv[2],'wb').write(rd(hit[0],0x200000))
