"""sysload.py <out> <secs per round> <stop file>: processor cores per program (all of them, the system's too) and the game's busiest threads and memory, one round per line"""
import ctypes as C, sys, time, struct, collections, os
N=C.WinDLL('ntdll'); K=C.WinDLL('kernel32')
def snap():
    n=C.c_ulong(0); size=1<<21
    while True:
        b=C.create_string_buffer(size); r=N.NtQuerySystemInformation(5,b,size,C.byref(n))&0xffffffff
        if r==0: break
        if r!=0xC0000004: raise OSError(hex(r))
        size*=2
    d=b.raw; o=0; P={}; T={}
    while True:
        nxt,nt=struct.unpack_from('<II',d,o); cr,ut,kt=struct.unpack_from('<qqq',d,o+32)
        ln,_,ptr=struct.unpack_from('<HH4xQ',d,o+56); pid,=struct.unpack_from('<Q',d,o+80)
        nm=C.string_at(ptr,ln).decode('utf-16le') if ln else 'Idle'
        P[pid]=(nm,(ut+kt)/1e7)
        if nm.startswith('ps2Entry'): T['mem']=struct.unpack_from('<I',d,o+16)+struct.unpack_from('<I',d,o+128)+struct.unpack_from('<Q',d,o+144)+struct.unpack_from('<Q',d,o+200)  # hard faults, faults, working set, private
        if nm.startswith('ps2Entry') or nm=='System':
            for i in range(nt):
                q=o+256+80*i; k,u=struct.unpack_from('<qq',d,q); tid,=struct.unpack_from('<Q',d,q+48); T[(nm[:6],tid)]=(k/1e7,u/1e7)
        if not nxt: break
        o+=nxt
    return P,T,time.time()
out,secs,stop=sys.argv[1],float(sys.argv[2]),sys.argv[3]; a=snap()
with open(out,'w') as f:
    while not os.path.exists(stop):
        time.sleep(secs); b=snap(); dt=b[2]-a[2]; c=collections.Counter()
        for p,(n,t) in b[0].items():
            if n!='Idle': c[n]+=(t-a[0].get(p,(n,0))[1])/dt
        ma,mb=a[1].pop('mem',None),b[1].get('mem'); mem=f' | game memory: {(mb[0]-ma[0])/dt:.0f} hard faults/s, {(mb[1]-ma[1])/dt:.0f} faults/s, {mb[2]>>20} of {mb[3]>>20} MB in memory' if ma and mb else ''
        th=sorted((((k+u)-sum(a[1].get(i,(0,0))))/dt,(k-a[1].get(i,(0,0))[0])/dt,i) for i,(k,u) in ((i,v) for i,v in b[1].items() if i!='mem'))[::-1]
        f.write(time.strftime('%H:%M:%S ')+'all %.1f | '%sum(c.values())+', '.join('%s %.2f'%x for x in c.most_common(9) if x[1]>.03)
          +' | threads '+' '.join('%s%d:%.2f(k%.2f)'%(i[0][0],i[1],t,k) for t,k,i in th[:22] if t>.04)+mem+'\n'); f.flush(); a=b
