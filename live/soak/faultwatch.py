"""faultwatch.py <tag> <exe> <launcher> <area or -> [extra]: starts the game and reports which code takes its page faults (function, thread,
size of the memory touched), once in the save's own place and once in the area given."""
import sys,time,runpy,re,collections,bisect,ctypes as C
from ctypes import wintypes as T
from pathlib import Path
tag,exe,launcher,area=sys.argv[1:5]; extra=sys.argv[5] if len(sys.argv)>5 else 'PS2X_ERROR_BOX=0'
A=Path(__file__).resolve().parent; mapf=A/'he0'/'maps-fw.txt'; mapf.write_text(area+'\n')
sys.argv=['sweep.py',tag,str(mapf),exe,launcher,'10',extra]
g=runpy.run_path(str(A/'sweep.py'),run_name='lib'); G=g['warp'].__globals__; say=g['say']
K=C.WinDLL('kernel32',use_last_error=True); K.OpenProcess.restype=T.HANDLE
H=T.HANDLE; V=C.c_void_p
for n,a in (('K32InitializeProcessForWsWatch',[H]),('K32GetWsChangesEx',[H,V,C.POINTER(T.DWORD)]),('K32EnumProcessModulesEx',[H,V,T.DWORD,C.POINTER(T.DWORD),T.DWORD]),
            ('K32GetModuleFileNameExW',[H,V,T.LPWSTR,T.DWORD]),('GetThreadDescription',[H,C.POINTER(V)]),('OpenThread',[T.DWORD,T.BOOL,T.DWORD])): getattr(K,n).argtypes=a
K.OpenThread.restype=H
class MI(C.Structure): _fields_=[('base',V),('size',T.DWORD),('entry',V)]
K.K32GetModuleInformation.argtypes=[H,V,C.POINTER(MI),T.DWORD]
if g['userplays'](): say('USER IS PLAYING'); sys.exit(1)
g['boot'](); pid=G['pid']; h=K.OpenProcess(0x1F0FFF,False,pid); assert h,C.get_last_error()
def modules():
    a=(V*1024)(); n=T.DWORD(); K.K32EnumProcessModulesEx(h,a,C.sizeof(a),C.byref(n),3); r=[]
    for m in a[:n.value//8]:
        i=MI(); K.K32GetModuleInformation(h,m,C.byref(i),C.sizeof(i)); b=C.create_unicode_buffer(400); K.K32GetModuleFileNameExW(h,m,b,400); r.append((i.base,i.size,Path(b.value).name))
    return sorted(r)
M=modules(); B=[m[0] for m in M]; syms=[]
for l in open(G['G']/(exe[:-4]+'.map'),errors='replace'):
    m=re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s',l)
    if m: syms.append((int(m[2],16),m[1]))
syms.sort(); SA=[s[0] for s in syms]
pref=next((int(m[1],16) for m in re.finditer(r'Preferred load address is ([0-9a-f]+)',open(G['G']/(exe[:-4]+'.map'),errors='replace').read(5000))),0x140000000)
def where(pc):
    i=bisect.bisect(B,pc)-1
    if i<0 or pc>=M[i][0]+M[i][1]: return 'kernel or unknown' if pc>>47 else f'? {pc:x}'
    if M[i][2].lower()==exe.lower():
        j=bisect.bisect(SA,pc-M[i][0]+pref)-1; return syms[j][1][:110]
    return f'{M[i][2]}+{pc-M[i][0]:x}'
def thr(t):
    x=K.OpenThread(0x800,False,t); p=V(); n=''
    if x and K.GetThreadDescription(x,C.byref(p))>=0 and p.value: n=C.wstring_at(p.value)
    return n or str(t)
assert K.K32InitializeProcessForWsWatch(h),C.get_last_error()
def watch(name,secs):
    buf=(C.c_ulonglong*(4*400000))(); seen=[]; t0=time.time(); lost=0
    cb=T.DWORD(C.sizeof(buf)); K.K32GetWsChangesEx(h,buf,C.byref(cb)); t0=time.time()
    while time.time()-t0<secs:
        time.sleep(.02); cb=T.DWORD(C.sizeof(buf))
        if not K.K32GetWsChangesEx(h,buf,C.byref(cb)):
            if C.get_last_error()!=259: lost+=1
            continue
        for i in range(0,len(buf),4):
            if buf[i]==0: break
            seen.append((buf[i],buf[i+1],buf[i+2],buf[i+3]))
    dt=time.time()-t0; f=collections.Counter(); pages=collections.defaultdict(set); t=collections.defaultdict(collections.Counter)
    for pc,va,ti,fl in seen: k=where(pc); f[k]+=1; pages[k].add(va>>12); t[k][ti]+=1
    say(f'{name}: {len(seen)/dt:.0f} faults/s seen, failed reads {lost}')
    for k,n in f.most_common(14): say(f'   {n/dt:7.0f}/s {len(pages[k])*4//1024:5d} MB touched  {k}  threads '+', '.join(f'{thr(a)}:{b/dt:.0f}' for a,b in t[k].most_common(3)))
try:
    watch('own place',6)
    if area!='-':
        t=time.time(); st=None
        while time.time()-t<40 and not (st and st[1]): st=g['state'](); time.sleep(.5)
        if st and st[1]: g['warp'](st[0],area); time.sleep(12); watch(area,6)
        else: say('no jump possible',st)
finally: g['kill']()
