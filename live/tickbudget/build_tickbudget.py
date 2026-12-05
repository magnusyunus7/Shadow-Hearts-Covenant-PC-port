# Builds ps2EntryRunner.vulkan-tickbudget.exe: the eetimer2 build (run-eetimer2-test.cmd) with this
# folder's iop_timrman.obj (claude-sndtimer's src plus patch_tickbudget.py: IOP timer callbacks
# get 20,000,000 instructions instead of 100,000, long ones are logged). Build claude-eetimer2
# first. Run from build_tickbudget.cmd.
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
obj = here / 'iop_timrman.obj'
subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / 'emulator' / 'imports' / 'iop_timrman.cpp')], check=True)

rsp = (work / 'claude-eetimer2' / 'eetimer2-link.rsp').read_text()
old = '"' + str(work / 'claude-sndtimer' / 'iop_timrman.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-eetimer2.pgd') == 1
shutil.copyfile(game / 'vu-gs-eetimer2.pgd', game / 'vu-gs-tickbudget.pgd')
rsp = rsp.replace('vu-gs-eetimer2.pgd', 'vu-gs-tickbudget.pgd')
assert rsp.count('ps2EntryRunner.vulkan-eetimer2.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-eetimer2.', 'ps2EntryRunner.vulkan-tickbudget.')
out = here / 'tickbudget-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-tickbudget.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-tickbudget.exe')
