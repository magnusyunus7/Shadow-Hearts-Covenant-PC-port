# Builds ps2EntryRunner.vulkan-iophist.exe: the dsrumble build with this folder's iop_emulator.obj
# (claude-gtlite's IOP emulator + the CD completion callback hold, see patch_hist.py) in place of
# claude-gtlite's. Run from build_cdseek.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
port = Path('C:/shc/port')

shutil.rmtree(here / 'src', ignore_errors=True)
shutil.copytree(work / 'claude-cdseek' / 'src', here / 'src')
subprocess.run(['py', '-3.13', '-I', str(here / 'patch_hist.py')], check=True)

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
shutil.copyfile(game / 'vu-gs-shard.pgd', game / 'vu-gs-iophist.pgd')
assert options.count('vu-gs-shard.pgd') == 1
options = options.replace('vu-gs-shard.pgd', 'vu-gs-iophist.pgd')
assert options.count('ps2EntryRunner.vulkan-shard.') >= 3
options = options.replace('ps2EntryRunner.vulkan-shard.', 'ps2EntryRunner.vulkan-iophist.')
out = here / 'iophist-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-iophist.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-iophist.exe')
