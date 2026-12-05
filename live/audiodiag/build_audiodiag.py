# Builds ps2EntryRunner.vulkan-audiodiag.exe: the vu1v2 build (run-vu1v2-test.cmd) with this
# folder's iop_memory.obj and iop_emulator.obj in place of claude-audio's. They are compiled from
# src\emulator (a copy of claude-audio\src) whose core\iop_spu2.h adds the "[spu2]" activity line
# (patch_diag.py; PS2X_AUDIO_STATS=1): notes started, voices sounding, peak levels before and
# after the master volumes, streamed sound data queued/played, volume registers. Sound output is
# unchanged. Build claude-vu1v2 first. Run from build_audiodiag.cmd.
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

rsp = (work / 'claude-vu1v2' / 'vu1v2-link.rsp').read_text()
for obj in objs:
    old = '"' + str(work / 'claude-audio' / obj.name) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-vu1v2.pgd') == 1
shutil.copyfile(game / 'vu-gs-vu1v2.pgd', game / 'vu-gs-audiodiag.pgd')
rsp = rsp.replace('vu-gs-vu1v2.pgd', 'vu-gs-audiodiag.pgd')
assert rsp.count('ps2EntryRunner.vulkan-vu1v2.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-vu1v2.', 'ps2EntryRunner.vulkan-audiodiag.')
out = here / 'audiodiag-link.rsp'
out.write_text(rsp, encoding='ascii')
subprocess.run(['link', f'@{out}'], cwd=game, check=True)
print('Built', game / 'ps2EntryRunner.vulkan-audiodiag.exe')
