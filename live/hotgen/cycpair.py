# cycpair.py <tag>...: game thread cycles per picture (millions), each 1 s turn against the mean of its two neighbours
from pathlib import Path
import re,sys,math,statistics as S
W=(Path(__file__).resolve().parent.parent.as_posix()+'/')
A=[];B=[]
for tag in sys.argv[1:]:
    t=[]
    for f in (W+'claude-boss/%s.run.out'%tag, W+'claude-stab/%s-1.run.log'%tag):
        try: r=[(int(a),int(p)/float(d),float(c)) for a,d,v,p,c in re.findall(r'^\[ab\] (\d) ([\d.]+) (\d+) (\d+) ([\d.]+)',open(f,encoding='latin1').read(),re.M)]
        except OSError: continue
        if len(r)>len(t): t=r
    a=[];b=[]
    for i in range(1,len(t)-1):
        if t[i-1][0]==t[i+1][0]!=t[i][0]:
            n=(t[i-1][2]+t[i+1][2])/2; on,off=(t[i][2],n) if t[i][0] else (n,t[i][2])
            if min(t[i-1][2],t[i+1][2])*1.25<max(t[i-1][2],t[i+1][2]): continue # the scene changed
            (a if t[i][1]<26 else b).append(math.log(on/off))
    A+=a;B+=b
    f=lambda g: '%+.1f%% (n %d, fewer in %d)'%(100*(math.exp(S.mean(g))-1),len(g),sum(v<0 for v in g)) if g else '-'
    print(tag,'slow',f(a),'| rest',f(b),'| cycles/picture off %.1fM on %.1fM'%tuple(S.mean(x[2] for x in t if x[0]==k) for k in (0,1)))
print('ALL slow',f(A),'| rest',f(B))
