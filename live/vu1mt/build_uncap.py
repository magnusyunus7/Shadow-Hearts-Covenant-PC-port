# Benchmark build (see claude-uncap): vu1mt without real-time pacing -> ps2EntryRunner.vulkan-vu1mt-uncap.exe
from pathlib import Path
import shutil, subprocess
here=Path(__file__).resolve().parent; work=here.parent; game=work/'vulkan-prototype'/'game'
r=(here/'vu1mt-link.rsp').read_text()
a=f'"{work/"claude-schedlite"/"EeScheduler.obj"}"'; assert r.count(a)==1
r=r.replace(a,f'"{work/"claude-uncap"/"EeScheduler.obj"}"')
shutil.copyfile(game/'vu-gs-vu1mt.pgd',game/'vu-gs-vu1mt-uncap.pgd')
r=r.replace('vu-gs-vu1mt.pgd','vu-gs-vu1mt-uncap.pgd').replace('ps2EntryRunner.vulkan-vu1mt.','ps2EntryRunner.vulkan-vu1mt-uncap.')
o=here/'uncap-link.rsp'; o.write_text(r,encoding='ascii')
x=subprocess.run(['link',f'@{o}'],cwd=game,capture_output=True,text=True)
print(x.returncode,(x.stdout+x.stderr)[-800:])
