"""drvsample.py <tag> <build> <map> <secs>: samples the busiest atio6axx thread of a running game from outside: Windows calls it sits in while it uses the processor, and driver call sites"""
import sys,time,runpy,os,collections,ctypes as C,struct,re
from ctypes import wintypes as T
from pathlib import Path
tag,build,mapn,secs=sys.argv[1:5]; A=Path(__file__).resolve().parent; mf=A/f'{tag}.map.txt'; mf.write_text(mapn+'\n'); os.environ['EACH']='1'
sys.argv=['thcost.py',tag,build,str(mf),'4']; src=(A/'thcost.py').read_text(); i=src.index("pad=A/f'{tag}.load.pad'"); exec(src[:i]); exec(src[i:src.index('\n',i)])
K.GetThreadContext.argtypes=[T.HANDLE,C.c_void_p]; K.SuspendThread.argtypes=K.ResumeThread.argtypes=[T.HANDLE]; K.ReadProcessMemory.argtypes=[T.HANDLE,C.c_void_p,C.c_void_p,C.c_size_t,C.c_void_p]
def exports(path):
    d=open(path,'rb').read(); pe=struct.unpack_from('<I',d,60)[0]; ns,=struct.unpack_from('<H',d,pe+6); oh,=struct.unpack_from('<H',d,pe+20); er,=struct.unpack_from('<I',d,pe+24+112); S=[struct.unpack_from('<IIII',d,pe+24+oh+40*k+8) for k in range(ns)]
    f=lambda r: next((r-v+p for vs,v,rs,p in S if v<=r<v+max(vs,rs)),None); o=f(er); nf,nn,af,an,ao=struct.unpack_from('<IIIII',d,o+20); R=[]
    for k in range(nn):
        q=f(struct.unpack_from('<I',d,f(an)+4*k)[0]); s=d[q:d.index(b'\0',q)].decode(); R.append((struct.unpack_from('<I',d,f(af)+4*struct.unpack_from('<H',d,f(ao)+2*k)[0])[0],s))
    return sorted(R)
import bisect
EX={m:exports('C:/Windows/System32/'+m) for m in ('win32u.dll','ntdll.dll')}
try:
    g['boot']()
    for n in range(60):
        st=g['state']()
        if st and st[1]: break
        time.sleep(1)
    g['warp'](st[0],mapn); time.sleep(12); a=snap(G['pid']); time.sleep(4); b=snap(G['pid'])
    tid=max((i for i in b if i in a and 'atio' in b[i][0]),key=lambda i:b[i][4]-a[i][4]); say('thread',tid,b[tid][0],(b[tid][4]-a[tid][4])/4/3200,'cores')
    p=K.OpenProcess(0x410,False,G['pid']); m=(C.c_void_p*512)(); n=T.DWORD(); PS.EnumProcessModulesEx(p,m,C.sizeof(m),C.byref(n),3); M=[]
    for x in m[:n.value//8]:
        q=MI(); PS.GetModuleInformation(p,x,C.byref(q),C.sizeof(q)); s=C.create_unicode_buffer(99); PS.GetModuleBaseNameW(p,x,s,99); M.append((q.b,q.s,s.value))
    def nm(v):
        for bb,s,nn in M:
            if bb<=v<bb+s:
                if nn in EX: k=bisect.bisect(EX[nn],(v-bb,'~'))-1; return EX[nn][k][1]
                return '%s+%x'%(nn[:12],v-bb)
    h=K.OpenThread(0x4A,False,tid); buf=C.create_string_buffer(1232+16); ad=(C.addressof(buf)+15)&~15; ctx=(C.c_char*1232).from_address(ad); H=collections.Counter(); H2=collections.Counter(); cy=C.c_ulonglong(); last=0; tot=0; hq=K.OpenThread(0x0840,False,tid); t=time.time()
    while time.time()-t<float(secs):
        K.QueryThreadCycleTime(hq,C.byref(cy)); now=cy.value; d=now-last if last else 0; last=now
        if d>20000:
            K.SuspendThread(h); struct.pack_into('<I',ctx,48,0x100003); ok=K.GetThreadContext(h,ad); sp,=struct.unpack_from('<Q',ctx,152); ip,=struct.unpack_from('<Q',ctx,248); st=C.create_string_buffer(4096); K.ReadProcessMemory(p,sp,st,4096,None); K.ResumeThread(h)
            f=[nm(ip)]+[y for y in (nm(v) for v in struct.unpack('<512Q',st.raw)) if y][:9]; H[f[0] if not f[0] or 'atio' not in f[0] else 'atio']+=d; H2[' < '.join(str(y) for y in f[:7])]+=d; tot+=d
        time.sleep(.0007)
    for k,v in H.most_common(14): say('%5.1f%% %s'%(100*v/tot,k))
    for k,v in H2.most_common(14): say('%5.1f%% %s'%(100*v/tot,k))
finally: g['kill']()
