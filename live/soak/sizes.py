"""sizes.py <folder>: over time, the private MB and count of blocks by size class"""
import json,sys,glob
cl=[(0,.25),(.25,1),(1,1.9),(1.9,2.4),(2.4,2.7),(2.7,3.3),(3.3,5),(5,8),(8,1e9)]
print('min  total  '+' '.join('%11s'%('%.4g-%.4g'%(a,b) if b<1e9 else '>%g'%a) for a,b in cl))
for f in sorted(glob.glob(sys.argv[1]+'/s*.json')):
    x=json.load(open(f)); v=[s/2**20 for s in x['al'].values()]; r=[]
    for a,b in cl: w=[s for s in v if a<=s<b]; r.append('%6.1f/%4d'%(sum(w),len(w)))
    print('%4.1f %6.1f '%(x['t']/60,sum(v)),' '.join(r))
