import re,sys
for t in sys.argv[1:]:
    L=open(f'sweep-{t}.txt').read().splitlines()
    v=[];err=0;und=0;low=[];reach=0;pe=pu=0
    for l in L:
        reach+='REACHED' in l
        m=re.search(r'vblanks ([\d ]+?) errors (\d+) underruns (\d+)',l)
        if not m: print(t,'?',l[:200]); continue
        a=[int(x) for x in m[1].split()]; v+=a
        if a and min(a)<50: low.append((l.split()[0],a))
        e,u=int(m[2]),int(m[3])
        err+=e-pe if e>=pe else e; und+=u-pu if u>=pu else u; pe,pu=e,u
    print(t,'areas',len(L),'reached',reach,'mean %.2f'%(sum(v)/len(v)),'min',min(v),'errors',err,'underruns',und)
    for x in low: print('   ',*x)
