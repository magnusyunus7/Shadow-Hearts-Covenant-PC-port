"""Every address in the function tables must be an entry (case) of the function source that is really linked."""
import csv, re, sys
from pathlib import Path
W=Path(sys.argv[1]); gen={}
for r in csv.DictReader(open(W/'claude-fullsrc/generated.csv',encoding='utf-8')):
    p=r['linked version']; gen[r['file'].lower()]=Path(p) if ':' in p else W/p
for a in sys.argv[2:]:                       # name=path : pretend this source is linked
    k,v=a.split('=',1); gen[k.lower()]=Path(v)
cases={}
def entries(name):
    if name not in cases:
        p=gen.get(name)
        cases[name]=None if p is None or not p.exists() else {int(x,16) for x in re.findall(r'case 0x([0-9a-fA-F]+)u?:',p.read_text(errors='replace'))}
    return cases[name]
total=bad=nosrc=0; badlist={}
def look(prefix,fn,addr):
    global total,bad,nosrc
    start=int(fn.rsplit('_0x',1)[1],16)
    if addr==start: return
    total+=1
    e=entries((prefix+fn+'.cpp').lower())
    if e is None: nosrc+=1; badlist.setdefault('NO SOURCE '+prefix+fn,[]).append(addr); return
    if addr not in e: bad+=1; badlist.setdefault(prefix+fn,[]).append(addr)
for name,path in gen.items():
    m=re.match(r'zz_ovl_(\w+?)_bank\.cpp',name)
    if not m: continue
    s=path.read_text(); base=int(re.search(r'tableBase = 0x([0-9A-Fa-f]+)',s)[1],16)
    fs=re.findall(r'^\s+(\w+_0x[0-9a-f]+),',s,re.M); runs=re.findall(r'\{(\d+)u, (\d+)u, (\d+)u\}',s); n=total
    for a,c,f in runs:
        for k in range(int(c)): look('zz_ovl_'+m[1].upper()+'_',fs[int(f)],base+4*(int(a)+k))
    print(m[1].upper(),path,len(fs),'functions',total-n,'inner entries')
s=gen.get('register_functions.cpp',Path('C:/shc/port/ps2xRuntime/src/runner/register_functions.cpp')).read_text(); n=total
for fn,a in re.findall(r'\] = (\w+_0x[0-9a-f]+); // 0x([0-9a-f]+)',s): look('',fn,int(a,16))
print('MAIN',total-n,'inner entries')
print('checked',total,'missing in the linked source',bad,'no source found',nosrc)
for k,v in list(badlist.items())[:40]: print('  ',k,len(v),[hex(x) for x in v[:6]])
