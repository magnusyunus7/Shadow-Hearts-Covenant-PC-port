"""Draws F9 captures with two versions of the drawing code and compares the video memory byte for byte (by its hash), and the time.

  py tools/dev/testbuild.py replay                                     the program with this checkout's code
  py tools/dev/testbuild.py replay --src ..\\shc-old --name old          and with the code before the change
  py tools/dev/picture/check.py captures --against out/test/bin/replay-old.exe
  py tools/dev/picture/check.py captures --write good.json             or keep the hashes of a good version (numbers, no pictures) ...
  py tools/dev/picture/check.py captures --against good.json           ... and compare with them later
  py tools/dev/picture/check.py capture_1.bin --passes 20              does the picture depend on the order of the threads?

Every capture is drawn in four ways: 8 and 3 threads with the graphics chip, 8 and 2 without (--modes 8:cpu,2:cpu if there is no chip
for it). A capture = <name>.bin + <name>.bin.gif; ".pre" pairs count too. Twenty captures from towns, battles and menus are a good set."""
import json
import os
import re
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c


def captures(places):
    out = []
    for p in map(Path, places):
        out += [f for f in sorted(p.rglob('*')) if f.suffix in ('.bin', '.pre')] if p.is_dir() else [p]
    good = [f for f in out if Path(f'{f}.gif').is_file() and f.stat().st_size == 4 << 20]
    if not good:
        raise c.Stop('No capture found. F9 in the game writes capture_1.bin, capture_1.bin.gif and more; play.py --f9 60 does too.')
    return good


def draw(exe, capture, mode, passes, env=None):
    workers, how = mode.split(':')
    e = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | dict(PS2X_GS_WORKERS=workers) | (env or {})
    r = subprocess.run([str(exe), how, str(passes), str(capture)], capture_output=True, text=True, errors='replace', env=e, timeout=1800)
    m = re.findall(r'vram=(\w+):(\d+)', r.stdout)
    if not m:
        return f'FAILED ({r.returncode}) {(r.stdout + r.stderr).strip()[-160:]}', 0.0
    best = float(re.search(r'best=([\d.]+)', r.stdout)[1])
    return ('+'.join(sorted(h for h, _ in m))), best


def main():
    p = c.parser(__doc__)
    p.add_argument('captures', nargs='+', help='files or folders')
    p.add_argument('--exe', default=str(c.TEST / 'bin/replay.exe'))
    p.add_argument('--against', metavar='EXE|JSON')
    p.add_argument('--write', metavar='JSON')
    p.add_argument('--modes', default='8:amd,3:amd,8:cpu,2:cpu')
    p.add_argument('--passes', type=int, default=1)
    p.add_argument('--env', action='append', metavar='A=1;B=2')
    o = p.parse_args()
    if not Path(o.exe).is_file():
        raise c.Stop(f'{o.exe} is missing: py tools/dev/testbuild.py replay')
    known = json.loads(Path(o.against).read_text()) if o.against and o.against.endswith('.json') else None
    if o.against and not Path(o.against).is_file():
        raise c.Stop(f'{o.against} does not exist')
    found, count, times = {}, dict(same=0, different=0, unknown=0, unstable=0, failed=0), [0.0, 0.0]
    for f in captures(o.captures):
        for mode in o.modes.split(','):
            got, t = draw(o.exe, f, mode, o.passes, c.pairs(o.env))
            key = f'{f.name} {mode}'
            found[key] = got
            want, t2 = (known.get(key), 0.0) if known is not None else draw(o.against, f, mode, o.passes) if o.against else (None, 0.0)
            times[0] += t
            times[1] += t2
            word = 'failed' if 'FAILED' in got else 'unstable' if '+' in got else 'unknown' if want is None else 'same' if got == want else 'different'
            count[word] += 1
            if word != 'same':
                print(f'{word.upper():9} {key}: {got}' + (f' instead of {want}' if word == 'different' else ''), flush=True)
    print(', '.join(f'{n} {k}' for k, n in count.items() if n) + f' | drawing took {times[0]:.2f} s' + (f', the other version {times[1]:.2f} s' if times[1] else ''))
    if o.write:
        Path(o.write).write_text(json.dumps(found, indent=1, sort_keys=True) + '\n')
    return 1 if count['different'] or count['unstable'] or count['failed'] else 0


if __name__ == '__main__':
    c.main(main)
