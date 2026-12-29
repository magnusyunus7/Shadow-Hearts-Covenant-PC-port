"""compiles claude-swmisc/ps2_runtime_fusion.cpp as claude-hotgen did; prints the object it replaces and the new one"""
from pathlib import Path
import subprocess,sys
work=Path(__file__).resolve().parent.parent; w=work/'claude-show'; d=work/'claude-swmisc'; o=work/'claude-hotgen'; subprocess.run([sys.executable,'-I',str(w/'patch_show.py')],check=True); subprocess.run([sys.executable,'-I',str(d/'patch_window.py')],check=True)
t=(o/'obj'/'ps2_runtime_fusion.rsp').read_text(); t=t.replace(str(o/'PS2_RUNTIME_FUSION.obj'),str(d/'PS2_RUNTIME_FUSION.obj')).replace('claude-hotgen\\hotgen-runtime.pdb','claude-swmisc\\swarm-runtime.pdb').replace(str(o/'ps2_runtime_fusion.cpp'),str(d/'ps2_runtime_fusion.cpp'))
if str(d/'ps2_runtime_fusion.cpp') not in t: t=t.replace((o/'ps2_runtime_fusion.cpp').as_posix(),str(d/'ps2_runtime_fusion.cpp'))
assert str(d/'PS2_RUNTIME_FUSION.obj') in t and 'claude-swmisc' in t.split()[-1]+t, t[-400:]
t=t.replace('/I. ',f'/I. /I"{o}" ',1); (d/'runtime.rsp').write_text(t)
r=subprocess.run(['cl',f'@{d/"runtime.rsp"}'],cwd=work/'vulkan-prototype'/'game',capture_output=True,text=True)
if r.returncode: sys.stderr.write('\n'.join(l for l in r.stdout.split('\n') if 'error' in l)[:3000]+r.stderr[:500]+t[-500:]); raise SystemExit(1)
print(o/'PS2_RUNTIME_FUSION.obj'); print(d/'PS2_RUNTIME_FUSION.obj')
