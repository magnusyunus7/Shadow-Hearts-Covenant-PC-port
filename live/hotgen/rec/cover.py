# cover.py <cov file>...: code blocks reached over all runs together
import sys
d={}
for f in sys.argv[1:]:
    for l in open(f):
        n,b,c=l.split(); o=d.get(n,'0'*int(b)); d[n]=''.join('1' if x!='0' or y!='0' else '0' for x,y in zip(o,c))
t=sum(map(len,d.values())); r=sum(x.count('1') for x in d.values()); print('%d functions, %d of %d blocks reached (%.1f%%)'%(len(d),r,t,100*r/t))
for n,x in sorted(d.items(),key=lambda k:-k[1].count('0'))[:12]: print('  %-26s %d of %d missing'%(n,x.count('0'),len(x)))
