# Builds ps2EntryRunner.vulkan-audio.exe: the gsraster build (run-gsraster-test.cmd) plus this
# folder's iop_memory.obj and iop_emulator.obj, compiled from src\emulator (a copy of
# C:\shc\port\ps2xIOP\src\emulator whose core\iop_spu2.h stretches the SPU2 output to real time
# with core\audio_stretch.h; PS2X_AUDIO_STRETCH=0 = old output). These two files are the only
# ones that include iop_spu2.h. Build claude-gsraster first. Run from build_audio.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path(r'C:\shc\port')

flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
objs = []
for src in ['emulator/core/iop_memory.cpp', 'emulator/iop_emulator.cpp']:
    obj = here / (Path(src).stem + '.obj')
    subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / src)], check=True)
    objs.append(obj)

rsp = (work / 'claude-gsraster' / 'gsraster-link.rsp').read_text()
assert rsp.count('vu-gs-gsraster.pgd') == 1
shutil.copyfile(game / 'vu-gs-gsraster.pgd', game / 'vu-gs-audio.pgd')
rsp = rsp.replace('vu-gs-gsraster.pgd', 'vu-gs-audio.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gsraster.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gsraster.', 'ps2EntryRunner.vulkan-audio.')
anchor = '/FORCE:MULTIPLE '
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + ' '.join(f'"{o}"' for o in objs) + ' ', 1)
out = here / 'audio-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-audio-verbose.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-4000:], r.stderr[-2000:])
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-audio.exe')
