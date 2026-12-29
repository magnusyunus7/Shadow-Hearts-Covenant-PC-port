"""run.cmd build_pgo4.py train|use [cpu=<GS_CPU_BACKEND source>] [front=<...>] [vu=<...>] [rt=<runtime obj>] [name=<build name for use>]
The swarm build with a new compiler profile. The three sources compiled here are copied to src\\<part>\\ and compiled with /pathmap, so the names of their local
functions no longer depend on the folder: a later change keeps its profile without rename.py if it is compiled the same way.
train: ps2EntryRunner.vulkan-pgo4train.exe (counts, slow), profile vu-gs-pgo4.pgd. use: ps2EntryRunner.vulkan-<name>.exe with merged\\oldprof.pgd (merge.py)."""
from pathlib import Path
import shutil,subprocess,sys,hashlib,time,re
here=Path(__file__).resolve().parent; work=here.parent; proto=work/'vulkan-prototype'; game=proto/'game'; FIX=r'c:\shcsrc'
mode=sys.argv[1]; assert mode in('train','use'); opt=dict(a.split('=',1) for a in sys.argv[2:])
name='pgo4train' if mode=='train' else opt.get('name','pgo4'); port=Path(r'C:\shc\port\ps2xRuntime')
def quiet():
    while (work/'claude-stab'/'QUIET').exists(): print('QUIET exists, waiting',flush=True); time.sleep(60)
rspf=(work/'claude-presfast'/'GS_FRONTEND.rsp').read_text(); rspc=(work/'claude-tlsfit'/'GS_CPU_BACKEND.rsp').read_text()
P={ # part: source, file name, the object it replaces in the swarm link list, options
 'front':(opt.get('front',work/'claude-wake'/'GS_FRONTEND_swarm.cpp'),'GS_FRONTEND.cpp',work/'claude-wake'/'GS_FRONTEND_swarm.obj',
          [f'/I{work/"claude-clutring"/"inc"}',f'/I{proto/"batched"}',f'/I{proto/"include"}',f'/I{game}'],rspf),
 'cpu':(opt.get('cpu',work/'claude-tlsfit'/'GS_CPU_BACKEND.cpp'),'GS_CPU_BACKEND.cpp',work/'claude-tlsfit'/'GS_CPU_BACKEND.obj',[f'/I{proto/"textured"}','/arch:AVX2'],rspc),
 'vu':(opt.get('vu',work/'claude-swvu'/'vu_core.cpp'),'vu_core.cpp',work/'claude-wake'/'vu_core_swarm.obj',
       ['/arch:AVX2','/I',str(work/'claude-vuaot'),'/I',str(port/'include'),'/I',str(port/'src'/'lib'/'Kernel'),'/I',str(port/'src'/'lib'/'vu'),'/I',r'C:\shc\port\ps2xIOP\include','/I',r'C:\shc\port\out\dbg\_deps\raylib-src\src'],
       '/nologo /c /O2 /fp:precise /MD /EHsc /std:c++20 /GL vu_core.cpp')}
q=(work/'claude-wake'/'swarm-link.rsp').read_text()
for part,(src,fn,old,args,rsp) in P.items():
    d=here/'src'/part; d.mkdir(parents=True,exist_ok=True); obj=d/fn.replace('.cpp','.obj'); s=Path(src).resolve().read_bytes()
    t=re.sub(r'/F[od]\S+\s','',rsp); assert t.rstrip().endswith(fn)
    a=['cl',*args,'/experimental:deterministic',f'/pathmap:{str(d).lower()}={FIX}',f'/Fo{obj.name}','@o.rsp']; key=hashlib.sha256(s+repr(a).encode()+t.encode()).hexdigest(); k=d/'key.txt'
    if obj.exists() and k.exists() and k.read_text()==key: print(part,'unchanged',src)
    else:
        quiet(); (d/fn).write_bytes(s); (d/'o.rsp').write_text(t); r=subprocess.run(a,cwd=d,capture_output=True,text=True); (d/'cl.log').write_text(r.stdout+r.stderr)
        if r.returncode: print(part,'\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
        k.write_text(key); print(part,'compiled',src,set(re.findall(rb'\?A0x[0-9a-f]{8}',obj.read_bytes())))
    assert q.count(str(old))==1,old; q=q.replace(str(old),str(obj))
rt=Path(opt.get('rt',work/'claude-swmisc'/'PS2_RUNTIME_FUSION.obj')); a=str(work/'claude-swmisc'/'PS2_RUNTIME_FUSION.obj'); assert q.count(a)==1
shutil.copyfile(rt,here/'src'/'PS2_RUNTIME_FUSION.obj'); q=q.replace(a,str(here/'src'/'PS2_RUNTIME_FUSION.obj'))
assert q.count('/USEPROFILE')==1 and q.count('vu-gs-swarm.pgd')==1; pgd='vu-gs-pgo4.pgd' if mode=='train' else f'vu-gs-{name}use.pgd'
q=q.replace('vu-gs-swarm.pgd',pgd).replace('ps2EntryRunner.vulkan-swarm.',f'ps2EntryRunner.vulkan-{name}.'); assert f'vulkan-{name}.exe' in q
if mode=='train':
    q=q.replace('/USEPROFILE','/GENPROFILE:NOEXACT'); quiet()
    inc=['/I'+str(proto/'batched')]+['/I'+x for x in (r'C:\shc\port\ps2xRuntime\include',r'C:\shc\port\ps2xRuntime\src\lib\Kernel',r'C:\shc\port\ps2xIOP\include',r'C:\shc\port\out\dbg\_deps\raylib-src\src')]
    r=subprocess.run(['cl','/nologo','/c','/O2','/MD','/EHsc','/std:c++20',*inc,'replay_hook.cpp'],cwd=here,capture_output=True,text=True)
    if r.returncode: print(r.stdout[-2000:]); raise SystemExit(1)
    a='"'+str(work/'claude-bufage'/'PS2_MEMORY.obj')+'"'; assert q.count(a)==1; q=q.replace(a,a+'\n"'+str(here/'replay_hook.obj')+'"')
else: shutil.copyfile(here/'merged'/'oldprof.pgd',game/pgd)
f=here/f'{name}-link.rsp'; f.write_text(q,encoding='ascii'); quiet(); t0=time.time()
r=subprocess.run(['link',f'@{f}'],cwd=game,capture_output=True,text=True); (here/f'link-{name}.log').write_text(r.stdout+r.stderr); print('link %.0f s'%(time.time()-t0))
if r.returncode: print((r.stdout+r.stderr)[-3000:]); raise SystemExit(1)
print('\n'.join(l[:160] for l in (r.stdout+r.stderr).split('\n') if 'profile data' in l or 'PG0' in l))
b=(game/'run-swarm-test.cmd').read_bytes(); old=b'ps2EntryRunner.vulkan-swarm.exe'; assert b.count(old)==1
(game/f'run-{name}-test.cmd').write_bytes(b.replace(old,f'ps2EntryRunner.vulkan-{name}.exe'.encode()))
(game/f'run-{name}-disc2.cmd').write_bytes((game/'run-swarm-disc2.cmd').read_bytes().replace(b'swarm',name.encode())); print('Built',name)
