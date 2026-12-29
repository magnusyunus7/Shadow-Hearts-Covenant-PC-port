"""pace.py <rounds> <passes> <slack> <base ENV> <ENV2>... -- <capture>...: paced replays (capture spread over slack x its flat-out time), cycles of all threads but the feeding one, in turns"""
import subprocess,sys,os,re,statistics as S
n,ps,sl=int(sys.argv[1]),sys.argv[2],float(sys.argv[3]); i=sys.argv.index('--'); V=sys.argv[4:i]; F=sys.argv[i+1:]
def run(v,f,p):
    e=dict(os.environ,PS2X_GS_BAND_SHIFT='4',PS2X_GS_WORKERS='8',PACE_US=str(p),**dict(x.split('=') for x in v.split(',') if x))
    o=subprocess.run([r'claude-swmisc\pacebench.exe','cpu','vulkan-prototype/batched/sprite.spv',ps,f,f+'.gif'],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,env=e).stdout.decode()
    m=re.search(r'others ([\d.]+) Gcyc.*avg=([\d.]+)s vram=(\w+)',o); return float(m[1]),float(m[2]),m[3]
A={v:[] for v in V}
for f in F:
    p=S.median(run(V[0],f,0)[1] for _ in range(3))*sl*1e6; d={v:[] for v in V}
    for k in range(n):
        for v in (V if k%2==0 else V[::-1]): d[v].append(run(v,f,p))
    assert len({x[2] for v in V for x in d[v]})==1
    print('%-14s %.2f Gcyc %.0f ms |'%(os.path.basename(f)[4:-4],S.median(x[0] for x in d[V[0]]),S.median(x[1] for x in d[V[0]])*1e3),end=' ')
    for v in V[1:]:
        r=[a[0]/b[0] for a,b in zip(d[v],d[V[0]])]; q=S.quantiles(r,n=4); A[v].append((S.median(r)-1)*100)
        print('%+.1f%% (%+.1f %+.1f) t %+.1f%%'%((S.median(r)-1)*100,(q[0]-1)*100,(q[2]-1)*100,(S.median(a[1]/b[1] for a,b in zip(d[v],d[V[0]]))-1)*100),end='  ')
    print(flush=True)
for v in V[1:]: print('mean %+.1f%%  %s'%(S.mean(A[v]),v))
