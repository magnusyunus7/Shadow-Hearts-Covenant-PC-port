# Builds ps2EntryRunner.vulkan-iopfast.exe: the speedpack build with this folder's iop_emulator.obj
# (patch_iopfast.py: IOP interpreter fast path, PS2X_IOP_FAST=0 off, PS2X_IOP_FAST_CHECK=1 compares).
# Run from build_iopfast.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path(r'C:\shc\port')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_iopfast.py')], check=True)
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{obj}', str(here / 'src' / 'emulator' / 'iop_emulator.cpp')], check=True)

rsp = (work / 'claude-speedpack' / 'speedpack-link.rsp').read_text()
old = '"' + str(work / 'claude-ioptrim' / 'iop_emulator.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{obj}"')
assert rsp.count('vu-gs-speedpack.pgd') == 1
shutil.copyfile(game / 'vu-gs-speedpack.pgd', game / 'vu-gs-iopfast.pgd')
rsp = rsp.replace('vu-gs-speedpack.pgd', 'vu-gs-iopfast.pgd')
assert rsp.count('ps2EntryRunner.vulkan-speedpack.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-speedpack.', 'ps2EntryRunner.vulkan-iopfast.')
out = here / 'iopfast-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopfast.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iopfast.exe')
