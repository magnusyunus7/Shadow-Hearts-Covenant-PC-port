# Test build for replay.ps1: ps2EntryRunner.vulkan-hhnolog.exe is the heaphint build with
# claude-nolog's stock game objects instead of this folder's inlined ones, so the replays of the two
# exes differ only in the inlined helpers (both print the heaphint replay's whole-RAM hash).
from pathlib import Path
import shutil, subprocess
here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
rsp = (work / 'claude-heaphint' / 'heaphint-link.rsp').read_text()
a = chr(92).join(['', 'claude-inline', 'obj', ''])
n = rsp.count(a)
assert n == 847, n
rsp = rsp.replace(a, chr(92).join(['', 'claude-nolog', 'obj', '']))
shutil.copyfile(game / 'vu-gs-heaphint.pgd', game / 'vu-gs-hhnolog.pgd')
rsp = rsp.replace('vu-gs-heaphint.pgd', 'vu-gs-hhnolog.pgd').replace('ps2EntryRunner.vulkan-heaphint.', 'ps2EntryRunner.vulkan-hhnolog.')
out = here / 'hhnolog-link.rsp'
out.write_text(rsp)
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-hhnolog.log').write_text(r.stdout + r.stderr)
assert r.returncode == 0, r.stdout[-2000:]
print('Built', game / 'ps2EntryRunner.vulkan-hhnolog.exe')
