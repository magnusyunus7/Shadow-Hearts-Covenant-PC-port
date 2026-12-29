"""run.cmd build.py <name> <patch script> <source>: ps2EntryRunner.vulkan-<name>.exe = the pgo3 build with another GS_FRONTEND.obj"""
from pathlib import Path
import shutil,subprocess,sys
name,patch,src0=sys.argv[1],sys.argv[2],None
here=Path(__file__).resolve().parent; work=here.parent; proto=work/'vulkan-prototype'; game=proto/'game'
subprocess.run([sys.executable,'-I',str(here/patch)],check=True)
o=f'GS_FRONTEND_{name}.obj'; c=f'GS_FRONTEND_{patch[6:-3]}.cpp'
t=(work/'claude-presfast'/'GS_FRONTEND.rsp').read_text().replace('/FoGS_FRONTEND.obj',f'/Fo{o}').replace('/FdGS_FRONTEND.pdb',f'/FdGS_FRONTEND_{name}.pdb'); assert 'GS_FRONTEND.cpp' in t
d=here/'src'/name; d.mkdir(parents=True,exist_ok=True); shutil.copyfile(here/c,d/'GS_FRONTEND.cpp'); (d/'GS_FRONTEND.rsp').write_text(t.replace(f'/Fo{o}',f'/Fo..\\..\\{o}'))
r=subprocess.run(['cl',f'/I{work/"claude-clutring"/"inc"}',f'/I{proto/"batched"}',f'/I{proto/"include"}',f'/I{game}','@GS_FRONTEND.rsp'],cwd=d,capture_output=True,text=True)
(here/f'build-{name}.log').write_text(r.stdout+r.stderr)
if r.returncode: print('\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
q=(work/'claude-pgo3'/'pgo3-link.rsp').read_text(); a=str(work/'claude-lean'/'GS_FRONTEND.obj'); assert q.count(a)==1
q=q.replace(a,str(here/o))
if (here/f'cpu_{patch[6:-3]}.py').exists():
    subprocess.run([sys.executable,'-I',str(here/f'cpu_{patch[6:-3]}.py')],check=True); co=f'GS_CPU_BACKEND_{name}.obj'
    t=(work/'claude-tlsfit'/'GS_CPU_BACKEND.rsp').read_text().replace('/FoGS_CPU_BACKEND.obj',f'/Fo{co}').replace('/FdGS_CPU_BACKEND.pdb',f'/FdGS_CPU_BACKEND_{name}.pdb'); assert 'GS_CPU_BACKEND.cpp' in t
    shutil.copyfile(here/f'GS_CPU_BACKEND_{patch[6:-3]}.cpp',d/'GS_CPU_BACKEND.cpp'); (d/'GS_CPU_BACKEND.rsp').write_text(t.replace(f'/Fo{co}',f'/Fo..\\..\\{co}'))
    r=subprocess.run(['cl',f'/I{proto/"textured"}','@GS_CPU_BACKEND.rsp','/arch:AVX2'],cwd=d,capture_output=True,text=True)
    if r.returncode: print('\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
    a=str(work/'claude-tlsfit'/'GS_CPU_BACKEND.obj'); assert q.count(a)==1; q=q.replace(a,str(here/co))
if (here/f'vu_{patch[6:-3]}.py').exists():
    subprocess.run([sys.executable,'-I',str(here/f'vu_{patch[6:-3]}.py')],check=True); vo=here/f'vu_core_{name}.obj'; rt=Path(r'C:\shc\port\ps2xRuntime')
    r=subprocess.run(['cl','/nologo','/c','/O2','/arch:AVX2','/fp:precise','/MD','/EHsc','/std:c++20','/GL','/I',str(work/'claude-vuaot'),'/I',str(rt/'include'),'/I',str(rt/'src'/'lib'/'Kernel'),'/I',str(rt/'src'/'lib'/'vu'),'/I',r'C:\shc\port\ps2xIOP\include','/I',r'C:\shc\port\out\dbg\_deps\raylib-src\src',f'/Fo{vo}',str(here/f'vu_core_{patch[6:-3]}.cpp')],cwd=here,capture_output=True,text=True)
    if r.returncode: print('\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]); raise SystemExit(1)
    a=str(work/'claude-vu16'/'vu_core.obj'); assert q.count(a)==1; q=q.replace(a,str(vo))
if (here/f'rt_{patch[6:-3]}.py').exists():
    r=subprocess.run([sys.executable,'-I',str(here/f'rt_{patch[6:-3]}.py')],capture_output=True,text=True)
    if r.returncode: print(r.stderr); raise SystemExit(1)
    a,b_=r.stdout.split('\n')[:2]; assert q.count(a)==1; q=q.replace(a,b_)
# local functions keep the names they have in the profile (these contain a hash of the source path)
for new,old in ((here/o,work/'claude-lean'/'GS_FRONTEND.obj'),(here/f'GS_CPU_BACKEND_{name}.obj',work/'claude-tlsfit'/'GS_CPU_BACKEND.obj'),(here/f'vu_core_{name}.obj',work/'claude-vu16'/'vu_core.obj')):
    if new.exists() and str(new) in q: print(subprocess.run([sys.executable,'-I',str(here/'rename.py'),str(new),str(old)],capture_output=True,text=True).stdout.split('\n')[1])
shutil.copyfile(work/'claude-pgo3'/'w6'/'oldprof.pgd',game/f'vu-gs-{name}.pgd')
q=q.replace('vu-gs-pgo3use.pgd',f'vu-gs-{name}.pgd').replace('ps2EntryRunner.vulkan-pgo3.',f'ps2EntryRunner.vulkan-{name}.'); assert f'vu-gs-{name}.pgd' in q and f'vulkan-{name}.exe' in q
(here/f'{name}-link.rsp').write_text(q,encoding='ascii')
r=subprocess.run(['link',f'@{here/(name+"-link.rsp")}'],cwd=game,capture_output=True,text=True); (here/f'link-{name}.log').write_text(r.stdout+r.stderr)
print('\n'.join(l for l in (r.stdout+r.stderr).split('\n') if 'error' in l or 'warning' in l)[-1500:])
if r.returncode: raise SystemExit(1)
b=(game/'run-pgo3-test.cmd').read_bytes().decode('ascii'); old='set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-pgo3.exe"'; assert b.count(old)==1
s3='set "PS2X_GS_BAND_SHIFT=3"'; assert b.count(s3)==1
b=b.replace(s3,'rem claude-wake: strips of 16 rows (was 8): each triangle is set up again in every strip it touches.\r\nset "PS2X_GS_BAND_SHIFT=4"')
(game/f'run-{name}-test.cmd').write_bytes(b.replace(old,old.replace('pgo3',name)).encode('ascii')); d2=(game/'run-pgo3-disc2.cmd').read_bytes(); (game/f'run-{name}-disc2.cmd').write_bytes(d2.replace(b'pgo3',name.encode())); print('Built',name)
