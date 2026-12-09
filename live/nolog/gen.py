# Writes compile.rsp (all unity files of the game code linked into the menusprite build, compiled
# with the original flags plus /FI nolog.h) and nolog-link.rsp's unity list.
from pathlib import Path
import re
here = Path(__file__).resolve().parent
work = here.parent
rsp = (work / 'claude-menusprite' / 'menusprite-link.rsp').read_text()
objs = re.findall(r'"([^"]*\.obj)"', rsp, flags=re.I)
unity = {}
for o in objs:
    m = re.search(r'unity_(\d+)_cxx\.obj$', o, flags=re.I)
    if m:
        n = int(m.group(1))
        assert n not in unity, n
        unity[n] = o
print('unity objs', len(unity), min(unity), max(unity))
assert sorted(unity) == list(range(len(unity))), 'gap'
base = (work / 'rng-unity_101_cxx.rsp').read_text().split('\n')[0]
base = re.sub(r'/Fo"[^"]*"', '/Fo"' + str(here / 'obj') + '\\\\"', base)
base = re.sub(r'/Fd"[^"]*"', '/Fd"' + str(here / 'obj' / 'nolog.pdb') + '"', base)
assert '/FIC:/SHC/PORT/OUT/DBG/PS2XRUNTIME/CMAKEFILES/PS2ENTRYRUNNER.DIR/RELEASE/CMAKE_PCH.HXX' in base
base = base.replace('/FIC:/SHC/PORT/OUT/DBG/PS2XRUNTIME/CMAKEFILES/PS2ENTRYRUNNER.DIR/RELEASE/CMAKE_PCH.HXX',
                    '/FIC:/SHC/PORT/OUT/DBG/PS2XRUNTIME/CMAKEFILES/PS2ENTRYRUNNER.DIR/RELEASE/CMAKE_PCH.HXX /FI"' + str(here / 'nolog.h') + '"')
base += ' /MP8 /FS'  # /MP16 ran out of compiler heap
U = r'C:\shc\port\out\dbg\ps2xRuntime\CMakeFiles\ps2EntryRunner.dir\Unity'
lines = [base] + [chr(34) + U + chr(92) + "unity_" + str(n) + "_cxx.cxx" + chr(34) for n in sorted(unity)]
(here / 'compile.rsp').write_text('\n'.join(lines) + '\n', encoding='ascii')
(here / 'unity-map.txt').write_text('\n'.join(f'{n} {unity[n]}' for n in sorted(unity)) + '\n')
