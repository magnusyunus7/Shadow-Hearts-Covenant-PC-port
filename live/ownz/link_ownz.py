# link_ownz.py: ps2EntryRunner.vulkan-ownz.exe = the robust build with this folder's GS_FRONTEND.obj and
# GS_CPU_BACKEND.obj (patch_ownz.py; compile with build_bench.cmd), and run-ownz-test.cmd on top of
# run-robust-test.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rsp = (work / 'claude-robust' / 'robust-link.rsp').read_text()
for n in ('GS_FRONTEND.obj', 'GS_CPU_BACKEND.obj'):
    o = f'"{work / "claude-gsown" / n}"'
    assert rsp.count(o) == 1, o
    rsp = rsp.replace(o, f'"{here / n}"')
assert rsp.count('vu-gs-robust.pgd') == 1 and rsp.count('ps2EntryRunner.vulkan-robust.') >= 3
shutil.copyfile(game / 'vu-gs-robust.pgd', game / 'vu-gs-ownz.pgd')
rsp = rsp.replace('vu-gs-robust.pgd', 'vu-gs-ownz.pgd').replace('ps2EntryRunner.vulkan-robust.', 'ps2EntryRunner.vulkan-ownz.')
out = here / 'ownz-link.rsp'
out.write_text(rsp, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-ownz.log').write_text(r.stdout + r.stderr)
if r.returncode != 0:
    print(r.stdout[-3000:], r.stderr[-3000:])
    raise SystemExit(r.returncode)
print('Built', game / 'ps2EntryRunner.vulkan-ownz.exe')

base = (game / 'run-robust-test.cmd').read_bytes().decode('ascii').replace('\r\n', '\n')
old_exe = 'set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-robust.exe"'
assert base.count(old_exe) == 1
head = '@echo off\nsetlocal\n'
assert base.startswith(head)
text = head + ('rem Feedback draws on several threads (claude-ownz): run-robust-test.cmd, but blur and glow sprites that\n'
               'rem   read the picture they draw into use the drawing threads when no pixel can read one drawn before it,\n'
               'rem   and a draw whose alpha test never passes no longer counts as writing depth.\n'
               'rem   --ownz-old = as before.\n'
               'for %%a in (%*) do if /i "%%~a"=="--ownz-old" set "PS2X_GS_OWNZ_OLD=1"\n'
               'rem Everything below is run-robust-test.cmd.\n') + base[len(head):]
text = text.replace(old_exe, old_exe.replace('robust', 'ownz'))
(game / 'run-ownz-test.cmd').write_bytes(text.replace('\n', '\r\n').encode('ascii'))
print('Wrote', game / 'run-ownz-test.cmd')
