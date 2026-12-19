# inv2.py <map> <tag>...: game functions by samples over the sampled saves (prof/<tag>-<save>), which of them hotgen has already, how busy each game thread is
import re,sys,bisect,collections,glob
import os; W=os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\','/')+'/'; H=W+'claude-hotgen/'
syms=[]
for l in open(sys.argv[1],errors='replace'):
    q=re.match(r'\s*([0-9a-f]{4}):[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s+\S*\s*(.*)',l)
    if q: syms.append((int(q[3],16),q[2],q[4].strip()))
syms.sort(); keys=[s[0] for s in syms]; C={}
def nm(r):
    if r not in C: C[r]=syms[bisect.bisect_right(keys,0x140000000+int(r,16))-1]
    return C[r]
WAIT=('ZwWait','ZwDelay','RtlSleepCond','ZwReadFile')
allg=collections.Counter(); ob={}
for tag in sys.argv[2:]:
    for f in sorted(glob.glob(H+'prof/%s-*.rip.csv'%tag)):
        th=collections.defaultdict(collections.Counter)
        for l in open(f):
            a=l.strip().split(',')
            if len(a)==3: th[a[1]][a[2]]+=1
        best=None
        for t,c in th.items():
            g=collections.Counter(); w=0
            for r,v in c.items():
                if r[0]=='@': w+=v*any(x in r for x in WAIT); continue
                s=nm(r)
                if s[1].startswith('?sub_') or s[1].startswith('?hot_'): g[s[1]]+=v; ob[s[1]]=s[2]
            if best is None or sum(g.values())>sum(best[1].values()): best=(t,g,w,sum(c.values()))
        t,g,w,n=best; hot=sum(v for k,v in g.items() if k.startswith('?hot_')); tot=sum(g.values())
        print('%-8s game thread %s: waiting %.0f%%, game code %.0f%% (regenerated %.0f%%, as before %.0f%%)'%(f[len(H)+5:-8],t,100*w/n,100*tot/n,100*hot/n,100*(tot-hot)/n))
        for k,v in g.items(): allg[k]+=v/n
left=[(k,v) for k,v in allg.most_common() if k.startswith('?sub_')]; s=sum(v for k,v in left)
print('not regenerated: %d functions'%len(left)); c=0
for i,(k,v) in enumerate(left):
    c+=v
    if i<25 or i+1 in (50,100,200,400): print('%4d %5.1f%% (sum %5.1f%%) %s %s'%(i+1,100*v/s,100*c/s,k[:60],ob[k]))
