# Builds ps2EntryRunner.vulkan-printfix.exe: the disctray build with this folder's LibC.obj
# (patch_printfix.py), and writes run-printfix-test.cmd on top of run-disctray-test.cmd.
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
stubs = Path(r'C:\shc\port\ps2xRuntime\src\lib\Kernel\Stubs')
subprocess.run([sys.executable, '-I', str(here / 'patch_printfix.py'), str(stubs / 'LibC.cpp')], check=True)
rsp = (work / 'claude-disctray' / 'CD-compile.rsp').read_text()
old_dir = str(work / 'claude-disctray')
for a, b in (('CD.obj', 'LibC.obj'), ('CD.cpp', 'LibC.cpp')):
    assert rsp.count(f'{old_dir}\\{a}') == 1, a
    rsp = rsp.replace(f'{old_dir}\\{a}', f'{here}\\{b}')
(here / 'LibC-compile.rsp').write_text(rsp)
subprocess.run(['cl', f'@{here / "LibC-compile.rsp"}'], check=True, cwd=stubs)

rsp = (work / 'claude-disctray' / 'disctray-link.rsp').read_text()
old = f'"{old_dir}\\CD.obj"'
assert rsp.count(old) == 1
rsp = rsp.replace(old, old + f'\n"{here}\\LibC.obj"' if '\n' in rsp else old + f' "{here}\\LibC.obj"')
assert rsp.count('vu-gs-disctray.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-disctray.') >= 3
shutil.copyfile(game / 'vu-gs-disctray.pgd', game / 'vu-gs-printfix.pgd')
rsp = rsp.replace('vu-gs-disctray.pgd', 'vu-gs-printfix.pgd')
rsp = rsp.replace('ps2EntryRunner.vulkan-disctray.', 'ps2EntryRunner.vulkan-printfix.')
out = here / 'printfix-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-printfix.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-printfix.exe')

base = (game / 'run-disctray-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-disctray.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Menu numbers (claude-printfix): run-disctray-test.cmd, but the second number of a text is right:\n'
               'rem   menu HP showed "293/  0" and the play time "15:00:35". To get the old numbers:\n'
               'rem   set PS2X_PRINTF_OLD=1 before starting.\n'
               'rem Everything below is run-disctray-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('disctray', 'printfix'))
(game / 'run-printfix-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-printfix-test.cmd')
