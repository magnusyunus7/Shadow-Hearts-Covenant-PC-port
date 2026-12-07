# Builds ps2EntryRunner.vulkan-cdseek.exe: the dsrumble build with this folder's iop_emulator.obj
# (claude-gtlite's IOP emulator + the CD completion callback hold, see patch_cdseek.py) in place of
# claude-gtlite's. Run from build_cdseek.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_cdseek.py')], check=True)

# Same flags as claude-gtlite / claude-iopfast.
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(here / 'src' / 'emulator' / 'iop_emulator.cpp')], check=True)

options = (work / 'claude-dsrumble' / 'dsrumble-link.rsp').read_text()
old_obj = f'"{work / "claude-gtlite" / "iop_emulator.obj"}"'
assert options.count(old_obj) == 1, old_obj
options = options.replace(old_obj, f'"{iop_obj}"')
shutil.copyfile(game / 'vu-gs-dsrumble.pgd', game / 'vu-gs-cdseek.pgd')
assert options.count('vu-gs-dsrumble.pgd') == 1
options = options.replace('vu-gs-dsrumble.pgd', 'vu-gs-cdseek.pgd')
assert options.count('ps2EntryRunner.vulkan-dsrumble.') >= 3
options = options.replace('ps2EntryRunner.vulkan-dsrumble.', 'ps2EntryRunner.vulkan-cdseek.')
out = here / 'cdseek-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-cdseek.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-cdseek.exe')
