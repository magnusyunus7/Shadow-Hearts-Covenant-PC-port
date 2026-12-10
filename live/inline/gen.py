# Writes compile.rsp: the 877 stock unity files of the recompiled game code (the ones the current
# builds link from claude-nolog\obj), compiled exactly as claude-nolog compiled them plus /FI inline.h
# after nolog.h, into this folder's obj\. The 52 units earlier fixes rebuilt from patched sources are
# not touched (see build_inline.py).
from pathlib import Path
import re
here = Path(__file__).resolve().parent
work = here.parent
nolog = work / 'claude-nolog'
link = (work / 'claude-onelookup' / 'onelookup-link.rsp').read_text()
stock = sorted(int(n) for n in re.findall(r'claude-nolog\\obj\\unity_(\d+)_cxx\.obj', link, flags=re.I))
assert len(stock) == 877 and len(set(stock)) == 877, len(stock)
lines = (nolog / 'compile.rsp').read_text().split('\n')
base = lines[0]
nolog_fi = '/FI"' + (nolog / 'nolog.h').as_posix() + '"'
assert base.count(nolog_fi) == 1
base = base.replace(nolog_fi, nolog_fi + ' /FI"' + (here / 'inline.h').as_posix() + '"')
old_fo = '/Fo"' + (nolog / 'obj').as_posix() + '/"'
assert base.count(old_fo) == 1, old_fo
base = base.replace(old_fo, '/Fo"' + (here / 'obj').as_posix() + '/"')
old_fd = '/Fd"' + (nolog / 'obj' / 'nolog.pdb').as_posix() + '"'
assert base.count(old_fd) == 1, old_fd
base = base.replace(old_fd, '/Fd"' + (here / 'obj' / 'inline.pdb').as_posix() + '"')
assert base.count(' /MP16') == 1
base = base.replace(' /MP16', ' /MP4')  # /MP16 ran out of compiler heap (claude-nolog); 7.4 GB machine
assert 'claude-nolog/obj' not in base and 'claude-nolog\obj' not in base
units = {}
for l in lines[1:]:
    m = re.search(r'unity_(\d+)_cxx\.cxx"$', l)
    if m:
        units[int(m.group(1))] = l
assert all(n in units for n in stock)
(here / 'compile.rsp').write_text('\n'.join([base] + [units[n] for n in stock]) + '\n', encoding='ascii')
print('compile.rsp:', len(stock), 'units')
