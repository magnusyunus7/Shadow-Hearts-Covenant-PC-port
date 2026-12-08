# Builds ps2EntryRunner.vulkan-iopscan.exe: the shard build with this folder's iop_emulator.obj
# (claude-cdseek's IOP emulator + sound driver channel-scan skip, see patch_scan.py), and writes
# run-iopscan-test.cmd. Build shardsplit first. Run from build_iopscan.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_scan.py')], check=True)

# Same flags as claude-gtlite / claude-iopfast.
flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
         '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
         '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
         '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_emulator.obj'
subprocess.run(['cl', *flags, f'/Fo{iop_obj}', str(here / 'src' / 'emulator' / 'iop_emulator.cpp')], check=True)

options = (work / 'claude-shardsplit' / 'shard-link.rsp').read_text()
old_obj = f'"{work / "claude-cdseek" / "iop_emulator.obj"}"'
assert options.count(old_obj) == 1, old_obj
options = options.replace(old_obj, f'"{iop_obj}"')
shutil.copyfile(game / 'vu-gs-shard.pgd', game / 'vu-gs-iopscan.pgd')
assert options.count('vu-gs-shard.pgd') == 1
options = options.replace('vu-gs-shard.pgd', 'vu-gs-iopscan.pgd')
assert options.count('ps2EntryRunner.vulkan-shard.') >= 3
options = options.replace('ps2EntryRunner.vulkan-shard.', 'ps2EntryRunner.vulkan-iopscan.')
out = here / 'iopscan-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iopscan.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iopscan.exe')

base = (game / 'run-shard-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-shard.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-iopscan.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Lighter sound driver (claude-iopscan): the shard build (run-shard-test.cmd), but the sound',
    'rem   driver loops that look at all 128 channels jump over channels with nothing to do (about a',
    'rem   third of all sound-chip instructions). Same emulated timing. PS2X_IOP_SCAN_SKIP=0 (or',
    'rem   --no-scan) = old, =2 = check mode.',
    'set "PS2X_IOP_SCAN_SKIP="',
    'if /i "%~1"=="--no-scan" set "PS2X_IOP_SCAN_SKIP=0"',
    'rem Everything below is run-shard-test.cmd.',
]
(game / 'run-iopscan-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-iopscan-test.cmd')
