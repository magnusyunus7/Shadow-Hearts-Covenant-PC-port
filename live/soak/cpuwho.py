"""cpuwho.py <out> <seconds> [step]: cores used per program name, system processes included (NtQuerySystemInformation), one line per step.
'gone' = busy time of no process in both lists: programs that ran only briefly, and interrupts."""
import sys,time,collections,struct,ctypes as C
N=C.WinDLL('ntdll'); K=C.WinDLL('kernel32'); Q=C.c_ulonglong; buf=C.create_string_buffer(4<<20); base=C.addressof(buf)
def snap():
    n=C.c_ulong(); r=N.NtQuerySystemInformation(5,buf,len(buf),C.byref(n)); assert r==0,hex(r&0xffffffff)
    o=0; d={}; mv=memoryview(buf)
    while True:
        nx,=struct.unpack_from('<I',mv,o); cr,ut,kt=struct.unpack_from('<qqq',mv,o+32); ln,=struct.unpack_from('<H',mv,o+56); p,=struct.unpack_from('<Q',mv,o+64); pid,=struct.unpack_from('<Q',mv,o+80); hf,=struct.unpack_from('<I',mv,o+16)
        nm=mv[p-base:p-base+ln].tobytes().decode('utf-16le') if p else 'Idle'; d[pid,cr]=(nm,(ut+kt)/1e7,hf)
        if not nx: break
        o+=nx
    i,k,u=Q(),Q(),Q(); K.GetSystemTimes(C.byref(i),C.byref(k),C.byref(u)); return d,(k.value+u.value-i.value)/1e7,time.time()
out,secs=sys.argv[1],float(sys.argv[2]); step=float(sys.argv[3]) if len(sys.argv)>3 else 15; end=time.time()+secs; a=snap()
while time.time()<end:
    time.sleep(step); b=snap(); d=b[2]-a[2]; c=collections.Counter(); h=collections.Counter()
    for p,(n,v,f) in b[0].items():
        if p[0]==0: idle=(v-a[0].get(p,(n,0,0))[1])/d; continue
        q=a[0].get(p,(n,0,0)); c[n]+=(v-q[1])/d; h[n]+=(f-q[2])/d
    t=(b[1]-a[1])/d; new=sum(1 for p in b[0] if p not in a[0])
    with open(out,'a') as f: f.write('%s all %.1f idle %.1f gone %.1f new %d | '%(time.strftime('%H:%M:%S'),t,idle,t-sum(c.values()),new)+' '.join('%s %.1f'%x for x in c.most_common(9) if x[1]>=.05)+' | disk reads/s '+' '.join('%s %.0f'%x for x in h.most_common(3) if x[1]>=1)+'\n')
    a=b
