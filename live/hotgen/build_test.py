# build_test.py: hottest.exe. Run from build_test.cmd.
import re,subprocess,sys,glob
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
here=Path(__file__).resolve().parent; work=here.parent; t=here/'test'
base=(work/'claude-inline'/'compile.rsp').read_text().split('\n')[0]
base=re.sub(r' /(Yu|Fp|Fo|Fd)"[^"]*"','',base); base=re.sub(r' /FI\S*CMAKE_PCH\.HXX','',base); base=re.sub(r' /FI"[^"]*"','',base).replace(' /MP4','').replace(' /FS','')
assert 'PCH' not in base.upper(), base
inc=' /I"%s" '%here.as_posix(); fi=' /FI"%s" /FI"%s" '%((work/'claude-nolog'/'nolog.h').as_posix(),(work/'claude-inline'/'inline.h').as_posix())
pre=' /FI"ps2_runtime.h" '
srcs=[l.split()[1] for l in (here/'top.txt').read_text().split('\n') if l.strip()]
import importlib.util; sp=importlib.util.spec_from_file_location('hotgen',here/'hotgen.py'); hg=importlib.util.module_from_spec(sp); sp.loader.exec_module(hg)
gen=''.join(p.read_text() for p in sorted((here/'gen').glob('hot_*.cpp')))
used=[s for s in srcs if 'HOLD_hot_' in gen and re.search(r'&(\w+::)?%s,'%re.search(r'(sub_\w+?_0x[0-9a-f]+)',s)[1],gen)]
N=12; files=[hg.find(s) for s in used]; files.sort(key=lambda p:-Path(p).stat().st_size); groups=[files[i::N] for i in range(N)]
jobs=[]
for i,g in enumerate(groups):
    hg.put(str(t/f'orig{i}.cpp'),'\n'.join('#include "%s"'%f for f in g)); jobs.append((f'orig{i}',t/f'orig{i}.cpp',base.replace('/O2 /Ob2','/Od')+pre+inc+fi))
units=sorted((here/'gen').glob('hot_*.cpp'))
for p in units: jobs.append((p.stem,p,base+pre+inc+fi+' /DHOT_COVERAGE'))
gp=sys.argv[1]
hg.put(str(t/'units.inc'),'#define HOT_GP %s\n'%gp+''.join('extern const HotUnit g_hotUnit%d;\n'%i for i in range(len(units)))+'static const HotUnit *const kUnits[] = {'+', '.join('&g_hotUnit%d'%i for i in range(len(units)))+'};\n')
jobs+=[('hot_slow',here/'hot_slow.cpp',base+pre+inc+fi),('hottest',t/'hottest.cpp',base+pre+inc)]
def run(j):
    n,p,f=j; o=t/(n+'.obj')
    if o.exists() and o.stat().st_mtime>max(p.stat().st_mtime,(here/'hot.h').stat().st_mtime,(t/'units.inc').stat().st_mtime if n=='hottest' else 0) and '-all' not in sys.argv: return n,0,'kept'
    r=t/(n+'.rsp'); r.write_text(f'{f} /Fo"{o.as_posix()}" "{p.as_posix()}"'); q=subprocess.run(['cl',f'@{r}'],capture_output=True,text=True,cwd=t); return n,q.returncode,q.stdout+q.stderr
with ThreadPoolExecutor(4) as ex: res=list(ex.map(run,jobs))
bad=[r for r in res if r[1]]
for n,c,s in bad: print(n,c,'\n'.join(x for x in s.split('\n') if 'error' in x)[:1500])
if bad: raise SystemExit(1)
(t/'link.rsp').write_text('/OUT:hottest.exe /NOLOGO /STACK:33554432 '+' '.join(n+'.obj' for n,_,_ in jobs)); q=subprocess.run(['link','@link.rsp'],capture_output=True,text=True,cwd=t); print(q.stdout[-3000:],q.returncode)
