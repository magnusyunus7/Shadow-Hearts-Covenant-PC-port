# Debug build: ps2EntryRunner.vulkan-iophist2.exe = the vifimg build with this folder's iop_emulator.obj
# (patch_hist2.py). No launcher: run it with bench.ps1 -launcher run-vifimg-test.cmd and
# -extra "PS2X_IOP_PCHIST=1;PS2X_IOP_PCHIST_RAM=<path>". Run from build_hist2.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')
subprocess.run([sys.executable, '-I', str(here / 'patch_hist2.py')], check=True)
src = here / 'src'
flags = ['/c', f'/I{src}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
emu = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{emu}', str(src / 'emulator' / 'iop_emulator.cpp')], check=True)
rsp = (work / 'claude-vifimg' / 'vifimg-link.rsp').read_text()
old = '"' + str(work / 'claude-iopcalls' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(emu) + '"')
shutil.copyfile(game / 'vu-gs-vifimg.pgd', game / 'vu-gs-iophist2.pgd')
rsp = rsp.replace('vu-gs-vifimg.pgd', 'vu-gs-iophist2.pgd')
rsp = rsp.replace('ps2EntryRunner.vulkan-vifimg.', 'ps2EntryRunner.vulkan-iophist2.')
out = here / 'iophist2-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iophist2.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-iophist2.exe')
