# Builds ps2EntryRunner.vulkan-newprog.exe: the playlog build with one more translated VU1 program (entry
# 0x01e8, 186 pairs, key 0xA6BDB144E14DD27C) that ran in the interpreter in the user's heavy area
# (2026-12-10 22:38-22:46, 15-18 fps). newprog_programs.cpp = merge.py + claude-vu1reg's xform passes +
# combine.py (PS2X_VU1_REG=0 = old translation, as before). Writes run-newprog-test.cmd.
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
includes = ['/I', str(work / 'claude-vu1reg'), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
obj = here / 'newprog_programs.obj'
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/bigobj']
               + includes + ['/Fo' + str(obj), str(here / 'newprog_programs.cpp')], check=True)
rsp = (work / 'claude-playlog' / 'playlog-link.rsp').read_text()
old = '"' + str(work / 'claude-vu1reg' / 'vu1reg_programs.obj') + '"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, '"' + str(obj) + '"')
assert rsp.count('vu-gs-playlog.pgd') == 1
shutil.copyfile(game / 'vu-gs-playlog.pgd', game / 'vu-gs-newprog.pgd')
rsp = rsp.replace('vu-gs-playlog.pgd', 'vu-gs-newprog.pgd')
assert rsp.count('ps2EntryRunner.vulkan-playlog.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-playlog.', 'ps2EntryRunner.vulkan-newprog.')
out = here / 'newprog-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-newprog.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-newprog.exe')

base = (game / 'run-playlog-test.cmd').read_bytes().decode('ascii')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-playlog.exe"'
assert base.count(old_exe) == 1
base = base.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-newprog.exe"')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal'
header = ['@echo off', 'setlocal',
          'rem New translated VU1 program (claude-newprog): run-playlog-test.cmd (logging, F6 recording) plus one more',
          'rem   translated VU1 program, the one that ran in the slow interpreter in the heavy area (entry 0x01e8,',
          'rem   186 pairs). Same results bit for bit as the interpreter on the recordings of that area.',
          'rem   Without it: run-playlog-test.cmd.',
          'rem Everything below is run-playlog-test.cmd.']
(game / 'run-newprog-test.cmd').write_bytes(('\r\n'.join(header + lines[2:])).encode('ascii'))
print('Wrote', game / 'run-newprog-test.cmd')
