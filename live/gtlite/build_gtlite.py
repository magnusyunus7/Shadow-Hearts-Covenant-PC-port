# Builds ps2EntryRunner.vulkan-gtlite.exe: the iopfast build with this folder's iop_emulator.obj
# (claude-iopfast sources + SPU2 clock without the mutex) and PS2_RUNTIME_FUSION.obj
# (claude-spellstall's runtime with a live_probe.h that reads probe.txt's timestamp at most every
# 250 ms). See patch_gtlite.py. Build claude-iopfast first. Run from build_gtlite.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path(r'C:\shc\port')
spellstall = work / 'claude-spellstall'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_gtlite.py')], check=True)

# IOP emulator (same flags as claude-iopfast).
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(here / 'src' / 'emulator' / 'iop_emulator.cpp')], check=True)

# Runtime (claude-spellstall's compile flags, this folder's source and live_probe.h).
rt = (spellstall / 'runtime-compile.rsp').read_text()
for old_path, new_path in ((spellstall / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj'),
                           (spellstall / 'spellstall-runtime.pdb', here / 'gtlite-runtime.pdb'),
                           (spellstall / 'ps2_runtime_fusion.cpp', here / 'ps2_runtime_fusion.cpp')):
    assert rt.count(str(old_path)) == 1, old_path
    rt = rt.replace(str(old_path), str(new_path))
rt_rsp = here / 'runtime-compile.rsp'
rt_rsp.write_text(rt, encoding='ascii')
subprocess.run(['cl', f'@{rt_rsp}'], cwd=game, check=True)

rsp = (work / 'claude-iopfast' / 'iopfast-link.rsp').read_text()
for old_obj, new_obj in ((work / 'claude-iopfast' / 'iop_emulator.obj', iop_obj),
                         (spellstall / 'PS2_RUNTIME_FUSION.obj', here / 'PS2_RUNTIME_FUSION.obj')):
    old = f'"{old_obj}"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, f'"{new_obj}"')
assert rsp.count('vu-gs-iopfast.pgd') == 1
shutil.copyfile(game / 'vu-gs-iopfast.pgd', game / 'vu-gs-gtlite.pgd')
rsp = rsp.replace('vu-gs-iopfast.pgd', 'vu-gs-gtlite.pgd')
assert rsp.count('ps2EntryRunner.vulkan-iopfast.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-iopfast.', 'ps2EntryRunner.vulkan-gtlite.')
out = here / 'gtlite-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-gtlite.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-gtlite.exe')
