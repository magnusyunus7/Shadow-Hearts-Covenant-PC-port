"""memwatch2.py <exe name part> <out folder> <seconds between> <stop file> [affinity hex]: waits for the game, makes it gentle (below normal
priority, only the given processor threads), then lists its private memory blocks again and again; only reads."""
import ctypes as C,sys,time,os,json,struct,subprocess,re
from ctypes import wintypes as T
name,out,every,stop=sys.argv[1],sys.argv[2],float(sys.argv[3]),sys.argv[4]; aff=int(sys.argv[5],16) if len(sys.argv)>5 else 0
os.makedirs(out,exist_ok=True); K=C.WinDLL('kernel32',use_last_error=True); N=C.WinDLL('ntdll')
class M(C.Structure): _fields_=[('b',C.c_ulonglong),('ab',C.c_ulonglong),('ap',T.DWORD),('pi',T.WORD),('sz',C.c_ulonglong),('st',T.DWORD),('pr',T.DWORD),('ty',T.DWORD)]
K.OpenProcess.restype=T.HANDLE; K.VirtualQueryEx.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(M),C.c_size_t]; K.VirtualQueryEx.restype=C.c_size_t
K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.POINTER(C.c_size_t)]
K.SetPriorityClass.argtypes=[T.HANDLE,T.DWORD]; K.SetProcessAffinityMask.argtypes=[T.HANDLE,C.c_size_t]; K.GetExitCodeProcess.argtypes=[T.HANDLE,C.POINTER(T.DWORD)]
N.NtQueryInformationProcess.argtypes=[T.HANDLE,C.c_int,C.c_void_p,T.ULONG,C.c_void_p]
def find():
    t=subprocess.run(['tasklist','/fo','csv','/nh'],capture_output=True,text=True,errors='replace').stdout
    r=[int(p) for n,p in re.findall(r'^"([^"]+)","(\d+)"',t,re.M) if name.lower() in n.lower()]; return r[0] if r else None
pid=None
while not pid and not os.path.exists(stop): pid=find(); time.sleep(1)
if not pid: raise SystemExit
h=K.OpenProcess(0x1F0FFF,False,pid); assert h,C.get_last_error()
print(time.strftime('%H:%M:%S'),'pid',pid,'priority',K.SetPriorityClass(h,0x4000),'affinity',K.SetProcessAffinityMask(h,aff) if aff else '-',flush=True)
def rd(a,n):
    b=C.create_string_buffer(n); g=C.c_size_t(); K.ReadProcessMemory(h,a,b,n,C.byref(g)); return b.raw[:g.value]
def heaps():
    p=(C.c_ulonglong*6)(); N.NtQueryInformationProcess(h,0,p,48,None); q=rd(p[1],0x100)
    n,=struct.unpack_from('<I',q,0xe8); a,=struct.unpack_from('<Q',q,0xf0); return list(struct.unpack('<%dQ'%n,rd(a,8*n)))
i=0; t0=time.time()
while not os.path.exists(stop):
    c=T.DWORD(); K.GetExitCodeProcess(h,C.byref(c))
    if c.value!=259: break
    a=0; m=M(); al={}
    while K.VirtualQueryEx(h,a,C.byref(m),C.sizeof(m)):
        if m.st==0x1000 and m.ty==0x20000: al[m.ab]=al.get(m.ab,0)+m.sz
        a=m.b+m.sz
    json.dump({'t':time.time()-t0,'heaps':heaps(),'al':al},open(f'{out}/s{i:03d}.json','w'))
    print(time.strftime('%H:%M:%S'),'private %.1f MB in %d blocks'%(sum(al.values())/2**20,len(al)),flush=True); i+=1
    for _ in range(int(every)):
        if os.path.exists(stop): break
        time.sleep(1)
