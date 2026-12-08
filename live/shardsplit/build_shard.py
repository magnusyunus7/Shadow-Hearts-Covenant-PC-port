# Builds ps2EntryRunner.vulkan-shard.exe: the gifpool build with this folder's GS_FRONTEND.obj
# (shatter pieces drawn by the helpers, patch_shard.py), and writes run-shard-test.cmd.
# Build gifpool first. Run from build_shard.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
proto = work / 'vulkan-prototype'

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_shard.py')], check=True)
shutil.copyfile(work / 'claude-gsbattle' / 'GS_FRONTEND.rsp', here / 'GS_FRONTEND.rsp')
subprocess.run(['cl', f'/I{proto / "batched"}', f'/I{proto / "include"}', f'/I{game}', '@GS_FRONTEND.rsp'],
               cwd=here, check=True)

rsp = (work / 'claude-gifpool' / 'gifpool-link.rsp').read_text()
old = f'"{work / "claude-gsbattle" / "GS_FRONTEND.obj"}"'
assert rsp.count(old) == 1, old
rsp = rsp.replace(old, f'"{here / "GS_FRONTEND.obj"}"')
assert rsp.count('vu-gs-gifpool.pgd') == 1
shutil.copyfile(game / 'vu-gs-gifpool.pgd', game / 'vu-gs-shard.pgd')
rsp = rsp.replace('vu-gs-gifpool.pgd', 'vu-gs-shard.pgd')
assert rsp.count('ps2EntryRunner.vulkan-gifpool.') >= 3
rsp = rsp.replace('ps2EntryRunner.vulkan-gifpool.', 'ps2EntryRunner.vulkan-shard.')
out = here / 'shard-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-shard.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-shard.exe')

base = (game / 'run-gifpool-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-gifpool.exe"'
body = '\r\n'.join(lines[2:])
assert body.count(old_exe) == 1, old_exe
body = body.replace(old_exe, 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-shard.exe"')
header = [
    '@echo off',
    'setlocal',
    'rem Shatter pieces on the GS helpers (claude-shardsplit): the gifpool build (run-gifpool-test.cmd),',
    'rem   but draws that only seem to read their own target (the battle-start shatter: about 2000',
    'rem   pieces cut from the saved screen) are drawn by the helper threads when the texels they can',
    'rem   reach miss the pages they write. Same pixels. PS2X_GS_SHARD_SPLIT=0 (or --no-shard) = old.',
    'set "PS2X_GS_SHARD_SPLIT="',
    'if /i "%~1"=="--no-shard" set "PS2X_GS_SHARD_SPLIT=0"',
    'rem Everything below is run-gifpool-test.cmd.',
]
(game / 'run-shard-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-shard-test.cmd')
