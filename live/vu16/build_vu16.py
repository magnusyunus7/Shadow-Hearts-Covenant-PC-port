# build_vu16.py: compiles this folder's vu_core.cpp (patch_vu16.py) as claude-vu1mt did, links
# ps2EntryRunner.vulkan-vu16.exe over the ownz build, and writes run-vu16-test.cmd on top of run-ownz-test.cmd.
from pathlib import Path
import shutil, subprocess, sys
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
runtime = Path(r'C:\shc\port\ps2xRuntime')
build = Path(r'C:\shc\port\out\dbg')
subprocess.run([sys.executable, '-I', str(here / 'patch_vu16.py')], check=True)
includes = ['/I', str(work / 'claude-vuaot'), '/I', str(runtime / 'include'), '/I', str(runtime / 'src' / 'lib' / 'Kernel'),
            '/I', str(runtime / 'src' / 'lib' / 'vu'), '/I', r'C:\shc\port\ps2xIOP\include',
            '/I', str(build / '_deps' / 'raylib-src' / 'src')]
subprocess.run(['cl', '/nologo', '/c', '/O2', '/arch:AVX2', '/fp:precise', '/MD', '/EHsc', '/std:c++20', '/GL']
               + includes + ['/Fo' + str(here / 'vu_core.obj'), str(here / 'vu_core.cpp')], check=True)
rsp = (work / 'claude-ownz' / 'ownz-link.rsp').read_text()
a = f'"{work / "claude-vu1mt" / "vu_core.obj"}"'
assert rsp.count(a) == 1
rsp = rsp.replace(a, f'"{here / "vu_core.obj"}"')
assert rsp.count('vu-gs-ownz.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-ownz.') >= 3
shutil.copyfile(game / 'vu-gs-ownz.pgd', game / 'vu-gs-vu16.pgd')
rsp = rsp.replace('vu-gs-ownz.pgd', 'vu-gs-vu16.pgd').replace('ps2EntryRunner.vulkan-ownz.', 'ps2EntryRunner.vulkan-vu16.')
out = here / 'vu16-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-vu16.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-vu16.exe')
base = (game / 'run-ownz-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-ownz.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem More drawing programs on several cores (claude-vu16): run-ownz-test.cmd, but two more VU1 programs\n'
               'rem   (the ones that hold back the slow forest and street areas) also run on the helper threads.\n'
               'rem   --vu16-old = only the two programs of run-ownz-test.cmd.\n'
               'for %%a in (%*) do if /i "%%~a"=="--vu16-old" set "PS2X_VU1_PAR_KEYS=none"\n'
               'rem Everything below is run-ownz-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('ownz', 'vu16'))
(game / 'run-vu16-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-vu16-test.cmd')
