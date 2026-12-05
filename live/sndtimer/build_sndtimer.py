# Builds ps2EntryRunner.vulkan-sndtimer.exe: the audiodiag build (run-audiodiag-test.cmd) with this
# folder's iop_memory.obj, iop_emulator.obj, iop_timrman.obj and iop_intrman.obj, compiled from
# src\emulator (claude-audiodiag\src plus patch_sndtimer.py): an IOP timer callback that does not
# return (instruction budget used up, or it yielded) keeps its timer running instead of having
# its leftover v0 taken as the next compare value or as "stop"; "[iop-timer]"/"[iop-intr]" log
# lines. PS2X_IOP_TIMER_KEEP=0 = old timer behaviour. Build claude-audiodiag first.
# Run from build_sndtimer.cmd.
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
for src in ['emulator/core/iop_memory.cpp', 'emulator/iop_emulator.cpp',
            'emulator/imports/iop_timrman.cpp', 'emulator/imports/iop_intrman.cpp']:
    obj = here / (Path(src).stem + '.obj')
    subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / src)], check=True)
    objs.append(obj)

rsp = (work / 'claude-audiodiag' / 'audiodiag-link.rsp').read_text()
for obj in objs[:2]:
    old = '"' + str(work / 'claude-audiodiag' / obj.name) + '"'
    assert rsp.count(old) == 1, old
    rsp = rsp.replace(old, '"' + str(obj) + '"')
anchor = '/FORCE:MULTIPLE '
assert rsp.count(anchor) == 1
rsp = rsp.replace(anchor, anchor + ' '.join(f'"{o}"' for o in objs[2:]) + ' ', 1)
assert rsp.count('vu-gs-audiodiag.pgd') == 1
shutil.copyfile(game / 'vu-gs-audiodiag.pgd', game / 'vu-gs-sndtimer.pgd')
rsp = rsp.replace('vu-gs-audiodiag.pgd', 'vu-gs-sndtimer.pgd')
assert rsp.count('ps2EntryRunner.vulkan-audiodiag.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-audiodiag.', 'ps2EntryRunner.vulkan-sndtimer.')
out = here / 'sndtimer-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-sndtimer.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if 'timrman' in line.lower() or 'intrman' in line.lower() or ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-sndtimer.exe')
