"""rename.py <new.obj> <old.obj>: gives local functions in new.obj the name marker (?A0x + hash of the source path) they have in old.obj, so that the compiler profile finds them"""
import re,sys,collections
def hs(b): return collections.Counter(re.findall(rb'\?A0x[0-9a-f]{8}',b))
n=open(sys.argv[1],'rb').read(); o=open(sys.argv[2],'rb').read(); a,b=hs(n),hs(o); print(a.most_common(3),b.most_common(3))
x=[k for k in a if k not in b]; y=[k for k in b if k not in a]
if len(x)==1 and len(y)==1: open(sys.argv[1],'wb').write(n.replace(x[0],y[0])); print('renamed',x[0],y[0],a[x[0]])
else: print('not clear',x,y)
