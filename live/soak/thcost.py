"""thcost.py <tag> <build> <maps> <secs>: a running game standing still in each area; per kind of thread: cores (cycles), share of the time in Windows (kernel), context switches a second"""
import sys,time,runpy,os,collections,ctypes as C,re
from ctypes import wintypes as T
from pathlib import Path
tag,build,mapsf,secs=sys.argv[1:5]; A=Path(__file__).resolve().parent
sys.argv=['sweep.py',tag,mapsf,f'ps2EntryRunner.vulkan-{build}.exe',f'run-{build}-test.cmd','10',os.environ.get('EXTRA','PS2X_ERROR_BOX=0')]
g=runpy.run_path(str(A/'sweep.py'),run_name='lib'); G=g['warp'].__globals__; say=g['say']
K=C.WinDLL('kernel32'); N=C.WinDLL('ntdll'); K.OpenThread.restype=T.HANDLE; K.GetThreadDescription.argtypes=[T.HANDLE,C.POINTER(C.c_void_p)]; K.QueryThreadCycleTime.argtypes=[T.HANDLE,C.POINTER(C.c_ulonglong)]; K.CloseHandle.argtypes=[T.HANDLE]
PS=C.WinDLL('psapi'); PS.GetModuleBaseNameW.argtypes=[T.HANDLE,C.c_void_p,C.c_wchar_p,T.DWORD]; PS.EnumProcessModulesEx.argtypes=[T.HANDLE,C.c_void_p,T.DWORD,C.c_void_p,T.DWORD]; K.OpenProcess.restype=T.HANDLE; N.NtQueryInformationThread.argtypes=[T.HANDLE,C.c_int,C.c_void_p,T.ULONG,C.c_void_p]; ST={}
class MI(C.Structure): _fields_=[('b',C.c_void_p),('s',T.DWORD),('e',C.c_void_p)]
PS.GetModuleInformation.argtypes=[T.HANDLE,C.c_void_p,C.POINTER(MI),T.DWORD]
def start(tid):
    if tid in ST: return ST[tid]
    h=K.OpenThread(0x40,False,tid); v=C.c_ulonglong(); N.NtQueryInformationThread(h,9,C.byref(v),8,None); p=K.OpenProcess(0x410,False,G['pid']); m=(C.c_void_p*512)(); n=T.DWORD(); PS.EnumProcessModulesEx(p,m,C.sizeof(m),C.byref(n),3); r='?'
    for x in m[:n.value//8]:
        i=MI(); PS.GetModuleInformation(p,x,C.byref(i),C.sizeof(i))
        if i.b and i.b<=v.value<i.b+i.s: b=C.create_unicode_buffer(99); PS.GetModuleBaseNameW(p,x,b,99); r=b.value[:14]+'+%x'%(v.value-i.b)
    ST[tid]=r; return r
def snap(pid):
    n=1<<21; b=C.create_string_buffer(n); assert N.NtQuerySystemInformation(5,b,n,None)==0; o=0; r={}
    while 1:
        nx,cnt=C.c_uint.from_buffer(b,o).value,C.c_uint.from_buffer(b,o+4).value
        if C.c_ulonglong.from_buffer(b,o+80).value==pid:
            for i in range(cnt):
                q=o+256+80*i; k,u=C.c_longlong.from_buffer(b,q).value,C.c_longlong.from_buffer(b,q+8).value; tid=C.c_ulonglong.from_buffer(b,q+48).value; sw=C.c_uint.from_buffer(b,q+64).value
                h=K.OpenThread(0x0840,False,tid); v=C.c_ulonglong(); nm=''
                if h:
                    K.QueryThreadCycleTime(h,C.byref(v)); p=C.c_void_p()
                    if K.GetThreadDescription(h,C.byref(p))>=0 and p.value: nm=C.wstring_at(p.value)
                    K.CloseHandle(h)
                nm=nm or ('t%d %s'%(tid,start(tid)) if os.environ.get('EACH') else ''); r[tid]=(re.sub(r'\s*#?\d+$','',nm) or '(no name)',k,u,sw,v.value)
        if not nx: return r
        o+=nx
pad=A/f'{tag}.load.pad'; pad.write_text('wait 15000\nrepeat 8 start 400 1500\ncross 400 3000\ncross 400 3000\nup 400 1000\ncross 400 15000\ncross 400 12000\n'); os.environ['SWEEP_PAD']=str(pad)
try:
    g['boot']()
    for m in [x.strip() for x in open(mapsf) if x.strip()]:
        for n in range(80):
            st=g['state']()
            if st and st[1]: break
            if n==20: g['kill'](); g['boot']()
            time.sleep(1)
        g['warp'](st[0],m); t=time.time()
        while time.time()-t<20 and not ((s:=g['state']()) and s[2]==m): time.sleep(.5)
        time.sleep(8); g['newlog'](); a=snap(G['pid']); t=time.time(); time.sleep(float(secs)); b=snap(G['pid']); d=time.time()-t; R=collections.defaultdict(lambda:[0,0,0,0,0])
        for i,(nm,k,u,sw,cy) in b.items():
            if i in a: x=R[nm]; x[0]+=1; x[1]+=k-a[i][1]; x[2]+=u-a[i][2]; x[3]+=sw-a[i][3]; x[4]+=cy-a[i][4]
        L=g['newlog'](); st=re.findall(r'vblanks per flip (\S+), speed jerk ([\d.]+), host jitter ([\d.]+)',L); dr=re.findall(r'window drawn ([\d.]+)',L); vb=re.findall(r'guest_vblank_per_s=([\d.]+)',L)
        say('%-9s SHOWN jitter ms %s | window %s | vblanks %s | vblanks per flip %s'%(m,' '.join(x[2] for x in st),' '.join(dr),' '.join(vb),' '.join(x[0] for x in st)))
        T5=[sum(x[i] for x in R.values()) for i in range(5)]
        for nm,x in [('ALL',T5)]+sorted(R.items(),key=lambda z:-z[1][4])[:int(os.environ.get('TOP','9'))]:
            say('%-9s %-30s %2d threads %5.2f cores (user %.2f)  kernel %4.1f%%  switches/s %7.0f'%(m,nm[:30],x[0],x[4]/d/3.2e9,x[2]/d/1e7,100*x[1]/max(x[1]+x[2],1),x[3]/d))
finally: g['kill']()
