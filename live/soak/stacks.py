"""stacks.py <pid> <exe's .map> [samples] [all]: call stacks of the threads of a running or stuck game, read from outside (each thread is held
for a moment per sample). Busy threads first; idle ones only with "all"."""
import sys,time,re,bisect,collections,ctypes as C
from ctypes import wintypes as T
from pathlib import Path
pid,mapf=int(sys.argv[1]),sys.argv[2]; N=int(sys.argv[3]) if len(sys.argv)>3 else 5; ALL='all' in sys.argv[4:]
K=C.WinDLL('kernel32',use_last_error=True); D=C.WinDLL('dbghelp',use_last_error=True); H=T.HANDLE; V=C.c_void_p; Q=C.c_ulonglong; W=T.DWORD
K.OpenProcess.restype=K.OpenThread.restype=K.CreateToolhelp32Snapshot.restype=H
for n,a in (('SuspendThread',[H]),('ResumeThread',[H]),('GetThreadContext',[H,V]),('CloseHandle',[H]),('GetThreadTimes',[H]+[C.POINTER(Q)]*4),
            ('K32EnumProcessModulesEx',[H,V,W,C.POINTER(W),W]),('K32GetModuleFileNameExW',[H,V,T.LPWSTR,W]),('GetThreadDescription',[H,C.POINTER(V)])): getattr(K,n).argtypes=a
class MI(C.Structure): _fields_=[('base',V),('size',W),('entry',V)]
K.K32GetModuleInformation.argtypes=[H,V,C.POINTER(MI),W]
class TE(C.Structure): _fields_=[('sz',W),('u',W),('tid',W),('pid',W),('bp',T.LONG),('dp',T.LONG),('f',W)]
class AD(C.Structure): _fields_=[('off',Q),('seg',T.WORD),('mode',W)]
class SF(C.Structure): _fields_=[('pc',AD),('ret',AD),('fr',AD),('st',AD),('bs',AD),('ft',V),('par',Q*4),('far',T.BOOL),('virt',T.BOOL),('res',Q*3),('kd',C.c_ubyte*256)]
D.SymInitializeW.argtypes=[H,T.LPCWSTR,T.BOOL]; D.SymFunctionTableAccess64.argtypes=[H,Q]; D.SymFunctionTableAccess64.restype=V
D.SymGetModuleBase64.argtypes=[H,Q]; D.SymGetModuleBase64.restype=Q
D.StackWalk64.argtypes=[W,H,H,C.POINTER(SF),V,V,V,V,V]
h=K.OpenProcess(0x1F0FFF,False,pid); assert h,C.get_last_error()
def modules():
    a=(V*1024)(); n=W(); K.K32EnumProcessModulesEx(h,a,C.sizeof(a),C.byref(n),3); r=[]
    for m in a[:n.value//8]:
        i=MI(); K.K32GetModuleInformation(h,m,C.byref(i),C.sizeof(i)); b=C.create_unicode_buffer(400); K.K32GetModuleFileNameExW(h,m,b,400); r.append((i.base,i.size,Path(b.value).name))
    return sorted(r)
M=modules(); B=[m[0] for m in M]; syms=[]; pref=0x140000000
for l in open(mapf,errors='replace'):
    m=re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s',l)
    if m: syms.append((int(m[2],16),m[1]))
    elif 'Preferred load address' in l: pref=int(l.split()[-1],16)
syms.sort(); SA=[s[0] for s in syms]
def where(pc):
    i=bisect.bisect(B,pc)-1
    if i<0 or pc>=M[i][0]+M[i][1]: return f'? {pc:x}'
    if M[i][2].lower().startswith('ps2entry'):
        j=bisect.bisect(SA,pc-M[i][0]+pref)-1; return f'{syms[j][1][:100]}+{pc-M[i][0]+pref-SA[j]:x}'
    return f'{M[i][2]}+{pc-M[i][0]:x}'
D.SymSetOptions(0x4); D.SymInitializeW(h,None,True)
S=K.CreateToolhelp32Snapshot(4,0); e=TE(); e.sz=C.sizeof(e); tids=[]; ok=K.Thread32First(H(S),C.byref(e))
while ok:
    if e.pid==pid: tids.append(e.tid)
    ok=K.Thread32Next(H(S),C.byref(e))
def cpu(t):
    a=[Q() for _ in range(4)]; K.GetThreadTimes(t,*[C.byref(x) for x in a]); return a[2].value+a[3].value
hs={t:K.OpenThread(0x1FFFFF,False,t) for t in tids}; c0={t:cpu(x) for t,x in hs.items() if x}; time.sleep(1); use={t:(cpu(hs[t])-c0[t])/1e5 for t in c0}
def name(x):
    p=V(); return C.wstring_at(p.value) if K.GetThreadDescription(x,C.byref(p))>=0 and p.value else ''
raw=C.create_string_buffer(1232+16); ctx=(C.addressof(raw)+15)&~15
def stack(x):
    if K.SuspendThread(x)==0xFFFFFFFF: return ['cannot stop it']
    try:
        C.memset(ctx,0,1232); C.c_uint.from_address(ctx+0x30).value=0x10000B
        if not K.GetThreadContext(x,ctx): return [f'no context, error {C.get_last_error()}']
        f=SF(); g=lambda o:Q.from_address(ctx+o).value
        f.pc.off,f.st.off,f.fr.off=g(0xF8),g(0x98),g(0xA0); f.pc.mode=f.st.mode=f.fr.mode=3; r=[]
        while len(r)<24 and D.StackWalk64(0x8664,h,x,C.byref(f),ctx,None,D.SymFunctionTableAccess64,D.SymGetModuleBase64,None) and f.pc.off: r.append(f.pc.off)
        return r
    finally: K.ResumeThread(x)
for t in sorted(use,key=use.get,reverse=True):
    if use[t]<1 and not ALL: continue
    seen=collections.Counter()
    for _ in range(N if use[t]>=1 else 1): seen[tuple(stack(hs[t]))]+=1; time.sleep(.05)
    print(f'== thread {t} {name(hs[t])} {use[t]:.0f}%')
    for s,n in seen.most_common(4): print(f'  {n}x '+' < '.join(where(p) if isinstance(p,int) else p for p in s))
