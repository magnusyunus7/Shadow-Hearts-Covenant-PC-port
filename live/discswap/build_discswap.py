# Builds ps2EntryRunner.vulkan-discswap2.exe: the rumble build plus disc changes (patch_discswap.py ->
# CD.cpp, Pad.cpp (rumble's + per-frame poll) and src/emulator/imports/iop_cdvd.cpp; discswap_win.cpp). CD.obj and discswap_win.obj go
# ahead of ps2_runtime.lib, iop_cdvd.obj ahead of ps2_iop.lib, so they replace the libraries' copies.
# Run from build_discswap.cmd.
from pathlib import Path
import shutil
import subprocess

here = Path(__file__).resolve().parent
work = here.parent
game = work / 'vulkan-prototype' / 'game'
stickfix = work / 'claude-stickfix'
rumble = work / 'claude-rumble'
stubs = Path('C:/shc/port/ps2xRuntime/src/lib/Kernel/Stubs')
port = Path('C:/shc/port')

subprocess.run(['py', '-3.13', '-I', str(here / 'patch_discswap.py')], check=True)

base = (stickfix / 'pad-compile.rsp').read_text()
runtime_objs = []
for name in ('CD', 'discswap_win', 'Pad'):
    flags = base
    for old_path, new_path in ((stickfix / 'ps2_pad.obj', here / f'{name}.obj'),
                               (stickfix / 'stickfix-pad.pdb', here / f'{name}.pdb'),
                               (stickfix / 'ps2_pad.cpp', here / f'{name}.cpp')):
        assert flags.count(str(old_path)) == 1, old_path
        flags = flags.replace(str(old_path), str(new_path))
    assert flags.count(f'/I"{stickfix}"') == 1
    flags = flags.replace(f'/I"{stickfix}"', f'/I"{here}" /I"{stubs}"')
    rsp = here / f'{name}-compile.rsp'
    rsp.write_text(flags, encoding='ascii')
    subprocess.run(['cl', f'@{rsp}'], cwd=game, check=True)
    runtime_objs.append(here / f'{name}.obj')

iop_flags = ['/c', f'/I{here / "src"}', f'/I{port / "ps2xIOP" / "include"}', f'/I{port / "ps2xIOP" / "src"}',
             '/nologo', '/W1', '/WX-', '/O2', '/Ob2', '/D_MBCS', '/DWIN32', '/D_WINDOWS', '/DNDEBUG',
             '/EHsc', '/MD', '/GS', '/fp:precise', '/Zc:wchar_t', '/Zc:forScope', '/Zc:inline', '/GR',
             '/std:c++20', '/bigobj', '/TP']
iop_obj = here / 'iop_cdvd.obj'
subprocess.run(['cl', *iop_flags, f'/Fo{iop_obj}', str(here / 'src' / 'emulator' / 'imports' / 'iop_cdvd.cpp')],
               check=True)

options = (rumble / 'rumble-link.rsp').read_text()
lib = '"C:\\shc\\port\\out\\dbg\\ps2xRuntime\\Release\\ps2_runtime.lib"'
assert options.count(lib) == 1, lib
options = options.replace(lib, ' '.join(f'"{o}"' for o in runtime_objs) + ' ' + lib)
# This folder's Pad.cpp (claude-rumble's plus the per-frame disc change poll) replaces rumble's.
rumble_pad = f'"{rumble / "Pad.obj"}"'
assert options.count(rumble_pad) == 1, rumble_pad
options = options.replace(rumble_pad + ' ', '')
assert options.count(f'"{here / "Pad.obj"}"') == 1
iop_lib = '"C:\\shc\\port\\out\\dbg\\ps2xIOP\\Release\\ps2_iop.lib"'
assert options.count(iop_lib) == 1, iop_lib
options = options.replace(iop_lib, f'"{iop_obj}" {iop_lib}')
shutil.copyfile(game / 'vu-gs-rumble.pgd', game / 'vu-gs-discswap2.pgd')
assert options.count('vu-gs-rumble.pgd') == 1
options = options.replace('vu-gs-rumble.pgd', 'vu-gs-discswap2.pgd')
assert options.count('ps2EntryRunner.vulkan-rumble.') >= 3
options = options.replace('ps2EntryRunner.vulkan-rumble.', 'ps2EntryRunner.vulkan-discswap2.')
out = here / 'discswap-link.rsp'
out.write_text(options, encoding='ascii')
r = subprocess.run(['link', f'@{out}'], cwd=game, capture_output=True, text=True)
(here / 'link-discswap2.log').write_text(r.stdout + r.stderr)
for line in (r.stdout + r.stderr).splitlines():
    if ' error ' in line.lower():
        print(line)
if r.returncode != 0:
    raise SystemExit(1)
print('Built', game / 'ps2EntryRunner.vulkan-discswap2.exe')
