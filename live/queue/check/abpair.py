# abpair.py <tag>...: each 1 s turn against the mean of its two neighbours with the other setting (pictures/s), slow stretches only
import re,sys,math,statistics as S
import os
W=os.environ['SHC_WORK']+'/' # folder with the claude-* folders
every=[]
for tag in sys.argv[1:]:
    t=[]
    for f in (W+'claude-boss/%s.run.out'%tag, W+'claude-stab/%s-1.run.log'%tag):
        r=[(int(a),float(d),int(p)) for a,d,v,p in re.findall(r'^\[ab\] (\d) ([\d.]+) (\d+) (\d+)',open(f,encoding='latin1').read(),re.M)]
        if len(r)>len(t): t=r
    x=[(a,p/d) for a,d,p in t]; g=[]
    for i in range(1,len(x)-1):
        if x[i-1][0]==x[i+1][0]!=x[i][0]:
            n=(x[i-1][1]+x[i+1][1])/2
            on,off=(x[i][1],n) if x[i][0] else (n,x[i][1])
            if (on+off)/2<26 and min(on,off)>3: g.append(math.log(on/off))
    every+=g
    print(tag,'turns',len(x),'slow comparisons',len(g),'on faster in',sum(v>0 for v in g),'mean %+.1f%%'%(100*(math.exp(S.mean(g))-1)) if g else '')
    print('   ',' '.join('%d:%.0f'%v for v in x if v[1]<29.3))
if len(every)>2: print('all: n',len(every),'mean %+.1f%%, median %+.1f%%, on faster in %d'%(100*(math.exp(S.mean(every))-1),100*(math.exp(S.median(every))-1),sum(v>0 for v in every)),'(neighbouring comparisons share turns)')
