# Builds ps2EntryRunner.vulkan-disctray.exe: the gsupload build with this folder's CD.obj
# (patch_disctray.py, compiled like claude-discswap's), and writes run-disctray-test.cmd on top of
# run-gsupload-test.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
subprocess.run([sys.executable, '-I', str(here / 'patch_disctray.py')], check=True)
old_dir = str(work / 'claude-discswap')
rsp = (work / 'claude-discswap' / 'CD-compile.rsp').read_text()
for name in ('CD.obj', 'CD.cpp'):
    assert rsp.count(f'{old_dir}\\{name}') == 1, name
    rsp = rsp.replace(f'{old_dir}\\{name}', f'{here}\\{name}')
(here / 'CD-compile.rsp').write_text(rsp)
subprocess.run(['cl', f'@{here / "CD-compile.rsp"}'], check=True, cwd=r'C:\shc\port\ps2xRuntime\src\lib\Kernel\Stubs')

rsp = (work / 'claude-gsupload' / 'gsupload-link.rsp').read_text()
old = f'"{old_dir}\\CD.obj"'
assert rsp.count(old) == 1
rsp = rsp.replace(old, f'"{here}\\CD.obj"')
assert rsp.count('vu-gs-gsupload.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-gsupload.') >= 3
shutil.copyfile(game / 'vu-gs-gsupload.pgd', game / 'vu-gs-disctray.pgd')
rsp = rsp.replace('vu-gs-gsupload.pgd', 'vu-gs-disctray.pgd')
rsp = rsp.replace('ps2EntryRunner.vulkan-gsupload.', 'ps2EntryRunner.vulkan-disctray.')
out = here / 'disctray-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-disctray.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-disctray.exe')

base = (game / 'run-gsupload-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gsupload.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Disc 2 (claude-disctray): run-gsupload-test.cmd, but Ctrl+F7 at the screen that asks for the other\n'
               'rem   disc now also tells the game the disc tray was opened; it used to stay on that screen.\n'
               'rem Everything below is run-gsupload-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('gsupload', 'disctray'))
(game / 'run-disctray-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-disctray-test.cmd')
