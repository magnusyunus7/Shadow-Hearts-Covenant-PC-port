"""hot.py <map> <prof> <function substring> <thread> <exe> : samples per instruction of one function, summed in blocks"""
import re,sys,subprocess,collections,bisect
mapf,prof,fn,th,exe=sys.argv[1:6]; base=0x140000000; S=[]
for l in open(mapf,errors='replace'):
    m=re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s',l)
    if m: S.append((int(m[2],16)-base,m[1]))
S.sort(); A=[a for a,_ in S]; i=next(k for k,(a,n) in enumerate(S) if fn in n); lo=S[i][0]; hi=next(a for a in A[i+1:] if a>lo)
H=collections.Counter(); on=False
for l in open(prof,errors='replace'):
    if l.startswith('== '): on='thread='+th+' ' in l; continue
    if on:
        m=re.match(r'(\d+) exe\+0x([0-9a-f]+) ',l)
        if m and lo<=int(m[2],16)<hi: H[int(m[2],16)]+=int(m[1])
print(S[i][1][:90],hex(lo),hi-lo,'bytes',sum(H.values()),'samples')
d=subprocess.run([r'dumpbin','/disasm:nobytes',f'/range:{base+lo:#x},{base+hi:#x}',exe],capture_output=True,text=True,errors='replace').stdout
I=[(int(m[1],16)-base,m[2]) for m in re.finditer(r'^\s+([0-9A-F]{16}): (.*)$',d,re.M)]
open(sys.argv[6],'w').write('\n'.join('%6x %6d  %s'%(a-lo,H.get(a,0),t) for a,t in I)); T=sum(H.values()) or 1; print(len(I),'instructions')
B=collections.Counter()
for a,n in H.items(): B[(a-lo)//256]+=n
for b in sorted(B):
    if B[b]/T>.004: print('%5x-%5x %5.1f%%'%(b*256,b*256+255,100*B[b]/T),'#'*int(200*B[b]/T))
