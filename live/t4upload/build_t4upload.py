# Builds ps2EntryRunner.vulkan-t4upload.exe: the titlesimd build with this folder's GS_CPU_BACKEND.obj
# (patch_t4upload.py: T4HL/T4HH/T8H texture uploads write 8 pixels at a time; PS2X_GS_UPLOAD_SIMD=0
# = old loops), and writes run-t4upload-test.cmd next to it. Build GS_CPU_BACKEND.obj first with
# build_bench.cmd. Run from build_t4upload.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'

rsp = (work / 'claude-titlesimd' / 'titlesimd-link.rsp').read_text()
old_obj = str(work / 'claude-titlesimd' / 'GS_CPU_BACKEND.obj')
assert rsp.count(f'"{old_obj}"') == 1, old_obj
rsp = rsp.replace(f'"{old_obj}"', f'"{here / "GS_CPU_BACKEND.obj"}"')
assert rsp.count('vu-gs-titlesimd.pgd') == 1
shutil.copyfile(game / 'vu-gs-titlesimd.pgd', game / 'vu-gs-t4upload.pgd')
rsp = rsp.replace('vu-gs-titlesimd.pgd', 'vu-gs-t4upload.pgd')
assert rsp.count('ps2EntryRunner.vulkan-titlesimd.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-titlesimd.', 'ps2EntryRunner.vulkan-t4upload.')
out = here / 't4upload-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-t4upload.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-t4upload.exe')

# Launcher: a header for this build, then run-titlesimd-test.cmd with the runner override changed.
base = (game / 'run-titlesimd-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-titlesimd.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-t4upload.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Faster 4/8-bit texture uploads (claude-t4upload): the titlesimd build (run-titlesimd-test.cmd),',
    'rem   but T4HL/T4HH/T8H texture uploads (the title screen sends ~0.5 MB of them every frame) write',
    'rem   8 pixels at a time (AVX2) instead of one byte at a time. Same VRAM (checked on all saved GS',
    'rem   captures). PS2X_GS_UPLOAD_SIMD=0 (or --no-upload-simd) = old loops.',
    'set "PS2X_GS_UPLOAD_SIMD="',
    'if /i "%~1"=="--no-upload-simd" set "PS2X_GS_UPLOAD_SIMD=0"',
    'rem Everything below is run-titlesimd-test.cmd.',
]
(game / 'run-t4upload-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-t4upload-test.cmd')
