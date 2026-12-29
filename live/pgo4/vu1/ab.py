"""ab.py <exe> <rounds> <env;env> <args> : LEAN modes in turns (forward, backward), median of kcyc per run and of wall; hashes must agree"""
import subprocess,os,re,sys,statistics as S,glob
exe,rep,modes,args=sys.argv[1],int(sys.argv[2]),sys.argv[3].split(','),sys.argv[4].split()
caps=sorted(glob.glob('../vulkan-prototype/game/vu1-captures/scene*.bin')); R={m:[] for m in modes}; H=set()
for r in range(rep):
    for m in (modes if r%2==0 else modes[::-1]):
        e=dict(os.environ,PS2X_VU1_LEAN=m.split('/')[0]); x=exe if '/' not in m else m.split('/')[1]
        o=subprocess.run(['./'+x]+args+caps,env=e,capture_output=True,text=True,timeout=120).stdout
        v=re.search(r'worker ([\d.]+) helpers ([\d.]+) front ([\d.]+) sum ([\d.]+) \| wall us/run ([\d.]+)',o); R[m].append([float(z) for z in v.groups()]); H.add(re.search(r'hash (\w+)',o)[1])
b=[S.median(c) for c in zip(*R[modes[0]])]
for m in modes:
    c=[S.median(z) for z in zip(*R[m])]; q=[x[3] for x in R[m]]; print('%-10s worker %6.1f helpers %6.1f front %5.1f sum %6.1f (%5.1f..%5.1f) wall %5.1f | sum %+.1f%% wall %+.1f%%'%((m,)+tuple(c[:4])+(min(q),max(q),c[4],100*(c[3]/b[3]-1),100*(c[4]/b[4]-1))))
print('hashes',H)
