"""samename.py <new.obj> <old.obj>: makes a /GL object find the compiler profile recorded with old.obj. Two things in it name the folder it was made in:
1. the options record (.cil$fg) with the paths of source, object and pdb: the linker finds the object's part of the profile by them;
2. the mark ?A0x........ (hash of the source path) in the names of local functions.
Both are taken from old.obj; the other options must be the same. The code itself is not touched."""
import sys,re,struct,collections
if len(sys.argv)!=3: print(__doc__); raise SystemExit('-h' not in sys.argv and '--help' not in sys.argv)
P,Q=sys.argv[1:3]; n=bytearray(open(P,'rb').read()); o=open(Q,'rb').read(); H=32 # anonymous object header, then an ordinary COFF header
def fg(x):
    ns,=struct.unpack_from('<H',x,H+2); oh,=struct.unpack_from('<H',x,H+16)
    for i in range(ns):
        a=H+20+oh+40*i
        if x[a:a+8].rstrip(b'\0')==b'.cil$fg': sz,pr=struct.unpack_from('<II',x,a+16); return a,sz,pr,bytes(x[H+pr:H+pr+sz])
    raise SystemExit('no .cil$fg: not made with /GL?')
a,sz,pr,rec=fg(n); old=fg(o)[3]
def bare(r):
    t=r[4:].split(b'\0'); i=t.index(b'-f'); return r[:4],sorted([x for k,x in enumerate(t) if k!=i+1 and x[:3] not in (b'-Fo',b'-Fd') and not x.startswith(b'-pathmap:')])
if bare(rec)!=bare(old): raise SystemExit('other options: %s\n%s'%(bare(rec),bare(old)))
d=len(old)-sz; at=H+pr; n[at:at+sz]=old
struct.pack_into('<I',n,a+16,len(old)); ns,=struct.unpack_from('<H',n,H+2); oh,=struct.unpack_from('<H',n,H+16)
for i in range(ns):
    e=H+20+oh+40*i; r,=struct.unpack_from('<I',n,e+20)
    if r>pr: struct.pack_into('<I',n,e+20,r+d)
sy,cnt=struct.unpack_from('<II',n,H+8); struct.pack_into('<I',n,H+8,sy+d); total,=struct.unpack_from('<I',n,28); struct.pack_into('<I',n,28,total+d) # SizeOfData
i=0; s=H+sy+d
while i<cnt: # the section symbol holds the size as well
    e=s+18*i; aux=n[e+17]
    if n[e:e+8].rstrip(b'\0')==b'.cil$fg' and aux and struct.unpack_from('<I',n,e+18)[0]==sz: struct.pack_into('<I',n,e+18,len(old))
    i+=1+aux
M=lambda b: collections.Counter(re.findall(rb'\?A0x[0-9a-f]{8}',bytes(b))); x,y=M(n),M(o); u=[k for k in x if k not in y]; v=[k for k in y if k not in x]
if len(u)==1 and len(v)==1: n=bytes(n).replace(u[0],v[0]); print('mark',u[0].decode(),'->',v[0].decode(),x[u[0]],'times')
elif u or v: raise SystemExit('marks not clear: %s %s'%(u,v))
open(P,'wb').write(n); print('record from',Q)
