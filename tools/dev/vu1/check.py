"""Checks the translated VU1 programs against the interpreter, without the game.

  py tools/dev/testbuild.py vu1
  py tools/dev/vu1/check.py vu1-captures            runs the captured programs both ways, then every program on made-up inputs
  py tools/dev/vu1/check.py scene1.bin scene2.bin --cases 900 --seed 5

A VU1 capture comes from the game: start it with PS2X_VU1_KEY_SAMPLE=<file> and press F6 in the scene (play.py: --env and your own
key, or PS2X_VU1_SAMPLE_AT_SECONDS). It holds code from the disc: keep it out of the repository. The programs for the second part are
read from out/disc/SLUS_210.41. Good = SAME for every capture and 0 different cases; exit code 0."""
import os
import struct
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c


def programs(to):
    """All programs of tools/vu1/vu1_table.py with the program memory they run in."""
    sys.path.insert(0, str(c.ROOT / 'tools/vu1'))
    import make_vu1 as m
    elf = c.OUT / 'disc' / c.build.BOOT[1][0]
    data = (elf if elf.exists() else c.disc_folder(1) / elf.name).read_bytes()
    images = [m.read_image(data, n) for n in range(len(m.table.IMAGES))]
    rows = m.table.PLAYED + m.table.PLAYED_DARK + m.table.PLAYED_HEAVY + m.table.OTHERS
    with open(to, 'wb') as f:
        for loaded, entry, _ in rows:
            memory = bytearray(0x4000)
            for n in loaded:
                memory[:len(images[n])] = images[n]
            f.write(struct.pack('<4sI', b'AOT1', entry) + memory)
    return len(rows)


def run(exe, args, aot):
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | ({} if aot else {'PS2X_VU1_AOT': '0'})
    r = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, errors='replace', env=env, timeout=3600)
    if r.returncode or not r.stdout.strip():
        raise c.Stop(f'{Path(exe).name} {args[0]}: code {r.returncode} {r.stderr[-200:]}')
    return r.stdout.splitlines(), r.stderr


def main():
    p = c.parser(__doc__)
    p.add_argument('captures', nargs='+')
    p.add_argument('--cases', type=int, default=300, help='made-up inputs per program (0 = none)')
    p.add_argument('--seed', type=int, default=5)
    p.add_argument('--name', help='programs built with testbuild.py vu1 --name')
    o = p.parse_args()
    replay, scan = (c.TEST / 'bin' / f'vu1-{x}{"-" + o.name if o.name else ""}.exe' for x in ('replay', 'scan'))
    if not replay.is_file() or not scan.is_file():
        raise c.Stop('Build the programs first: py tools/dev/testbuild.py vu1')
    files = [f for x in map(Path, o.captures) for f in (sorted(x.glob('*.bin')) if x.is_dir() else [x])]
    files = [f for f in files if f.is_file() and open(f, 'rb').read(4) == b'VUC1']
    if not files:
        raise c.Stop('No VU1 capture among these files.')
    bad = 0
    for f in files:
        a, b = (run(replay, [f, 3], aot)[0][-1].rpartition(' seconds=') for aot in (True, False))
        same = a[0] == b[0]
        bad += not same
        print(f'{"SAME" if same else "DIFFERENT"} {f.name}: {a[0].split(" checksum")[0]} | translated {a[2]} s, interpreter {b[2]} s', flush=True)
        if not same:
            print(f'  {a[0]}\n  {b[0]}')
    if o.cases:
        table = c.TEST / 'vu1-programs.bin'
        n = programs(table)
        on, off = (run(scan, [table, o.cases, o.seed, *files], aot)[0] for aot in (True, False))
        wrong = [(x, y) for x, y in zip(on, off) if x != y]
        bad += len(wrong) + (len(on) != len(off))
        print(f'{n} programs, {len(on)} cases with made-up inputs: {len(wrong)} different')
        for x, y in wrong[:5]:
            print(f'  translated {x}\n  interpreter {y}')
    return 1 if bad else 0


if __name__ == '__main__':
    c.main(main)
