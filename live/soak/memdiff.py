"""memdiff.py <a.json> <b.json>: which private blocks grew, appeared or went"""
import json,sys
a,b=[json.load(open(x)) for x in sys.argv[1:3]]; A,B=[{int(k):v for k,v in x['al'].items()} for x in (a,b)]; H=set(b['heaps'])
mb=lambda x:x/2**20; print('%.0f s -> %.0f s: %.1f -> %.1f MB'%(a['t'],b['t'],mb(sum(A.values())),mb(sum(B.values()))))
r=[(B.get(k,0)-A.get(k,0),k) for k in set(A)|set(B)]; g=[x for x in r if x[0]>0]; l=[x for x in r if x[0]<0]
new=[k for k in B if k not in A]; print('grew in place %.1f, new blocks %.1f (%d), shrank or went %.1f'%(mb(sum(d for d,k in g if k in A)),mb(sum(B[k] for k in new)),len(new),mb(sum(d for d,k in l))))
for d,k in sorted(r,key=lambda x:-abs(x[0]))[:18]: print('%14x %+8.2f MB now %8.2f %s%s'%(k,mb(d),mb(B.get(k,0)),'new ' if k in new else '','heap' if k in H else ''))
