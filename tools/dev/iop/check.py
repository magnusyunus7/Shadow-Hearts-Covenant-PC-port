"""Checks the translated code of the sound driver against the interpreter, without the game: from random states and with changed instructions.

  py tools/dev/testbuild.py iop
  py tools/dev/iop/check.py out/test/frozen.iop --rounds 3

Needed: a dump of the 2 MB memory of the PS2's second processor, made while the game runs: py tools/dev/debug/look.py <process id> --iop <file>
(it holds code from the disc: keep it out of the repository). The driver files come from out/disc/MODULES.
Good = "0 differ" for the loader and "0 mismatches" at the end; exit code 0."""
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c


def main():
    p = c.parser(__doc__)
    p.add_argument('dump')
    p.add_argument('--rounds', type=int, default=2)
    p.add_argument('--exe', default=str(c.TEST / 'bin/iop.exe'))
    p.add_argument('--at', metavar='HEX', help='tell more about mismatches of this entry point')
    o = p.parse_args()
    if not Path(o.exe).is_file():
        raise c.Stop(f'{o.exe} is missing: py tools/dev/testbuild.py iop')
    if not Path(o.dump).is_file() or Path(o.dump).stat().st_size != 2 << 20:
        raise c.Stop(f'{o.dump} is not a dump of 2 MB')
    modules = c.OUT / 'disc/MODULES'
    if not modules.is_dir():
        modules = c.disc_folder(1) / 'MODULES'
    r = subprocess.run([o.exe, str(modules), o.dump, str(o.rounds)] + ([o.at] if o.at else []), capture_output=True, text=True, errors='replace')
    print(r.stdout, end='')
    if r.returncode or 'translated against interpreter' not in r.stdout:
        print(r.stderr[-1500:])
        print(f'NOT GOOD (code {r.returncode})')
        return 1
    return 0


if __name__ == '__main__':
    c.main(main)
