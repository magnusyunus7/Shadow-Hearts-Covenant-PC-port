"""fnsamples.py prof map thread substr... : samples (absolute) with any stack frame matching each substr, in thread"""
import re, bisect, sys
from collections import Counter
prof, mp, thr = sys.argv[1], sys.argv[2], sys.argv[3]; keys = sys.argv[4:]
base=0x140000000; addrs=[]; names=[]; pub=False
sym=re.compile(r'^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s')
for line in open(mp, errors='replace'):
    if 'Publics by Value' in line: pub=True; continue
    if pub:
        m=sym.match(line)
        if m: addrs.append(int(m.group(2),16)); names.append(m.group(1))
o=sorted(range(len(addrs)), key=addrs.__getitem__); addrs=[addrs[i] for i in o]; names=[names[i] for i in o]
def nm(f):
    if not f.startswith('exe+'): return f.split('+')[0]
    a=base+int(f[4:],16); i=bisect.bisect_right(addrs,a)-1; return names[i]
thread=None; c=Counter(); tot=0
for line in open(prof):
    if line.startswith('=='): thread=re.search(r'thread=(\S+)',line).group(1); continue
    if line.startswith('#') or thread!=thr: continue
    p=line.split(); n=int(p[0]); stack=[nm(f) for f in [p[1]]+p[3:]]; tot+=n
    for k in keys:
        if any(k in s for s in stack): c[k]+=n
print(prof, thr, 'total', tot, ' '.join(f'{k}={c[k]}' for k in keys))
