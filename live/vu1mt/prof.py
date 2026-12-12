# prof.py <map> <prof> <intervals a,b,..>: per thread, busy share and top self / inclusive-at-first-exe-frame functions
import bisect, collections, re, sys
mapf,proff,ivs=sys.argv[1],sys.argv[2],set(int(x) for x in sys.argv[3].split(','))
base=0x140000000; syms=[]
for line in open(mapf,errors='replace'):
    m=re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s',line)
    if m: syms.append((int(m.group(2),16)-base,m.group(1)))
    elif 'Preferred load address is' in line: base=int(line.split()[-1],16)
syms.sort(); A=[a for a,_ in syms]
def name(t):
    if not t.startswith('exe+'): return t
    i=bisect.bisect_right(A,int(t[4:],16))-1
    n=syms[i][1] if i>=0 else '?'
    m=re.match(r'\?+(\$?\w+)@?([\w$]*)',n); return (m.group(1)+'@'+m.group(2)) if m else n[:40]
tot=collections.Counter(); S=collections.defaultdict(collections.Counter); cur=None
for line in open(proff,errors='replace'):
    m=re.match(r'== interval (\d+) thread=(\S+) samples=(\d+)',line)
    if m:
        cur=m.group(2) if int(m.group(1)) in ivs else None
        if cur: tot[cur]+=int(m.group(3))
        continue
    if cur is None: continue
    m=re.match(r'(\d+) (\S+) \| ?(.*)',line)
    if not m: continue
    fr=m.group(3).split(); fr0=name(fr[0]) if fr else '-'
    top=m.group(2)
    k=(name(top) if top.startswith('exe+') else top.split('+')[0]+'+'+top.split('+')[1]+' < '+' < '.join(name(f) for f in fr[:3]))
    S[cur][k]+=int(m.group(1))
for th,t in tot.most_common():
    print('==',th,t)
    for k,v in S[th].most_common(11 if th in('game','mtvu','gsfront') or 'vu1par' in th else 5): print('   %5.1f%% %s'%(100*v/t,k[:150]))
