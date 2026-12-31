"""Finds the function for an address in the linker's map (out/link/SHC.map or beside the test version).

  py tools/dev/debug/symbols.py out/link/SHC.map exe+0x1a2b30 1407f0010     offsets from a profile or crash report, or full addresses

For a crash: Windows' Event Viewer (Windows Logs, Application, "Application Error") gives the "fault offset"; write it as exe+0x<offset>.
The map must be from the same link as the program."""
import bisect
import re
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c


class Map:
    def __init__(self, path):
        if not Path(path).is_file():
            raise c.Stop(f'{path} does not exist. The linker writes it beside the program.')
        self.base, rows = 0x140000000, []
        with open(path, errors='replace') as f:
            for l in f:
                m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', l)
                if m:
                    rows.append((int(m[2], 16), m[1]))
                elif 'Preferred load address is' in l:
                    self.base = int(l.split()[-1], 16)
        if not rows:
            raise c.Stop(f'{path} is not a map of the linker.')
        rows.sort()
        self.at, self.names = [a for a, _ in rows], [n for _, n in rows]

    def name(self, offset):
        """(name, distance) for an offset from the start of the program."""
        i = bisect.bisect_right(self.at, self.base + offset) - 1
        return (self.names[i], self.base + offset - self.at[i]) if i >= 0 else (f'exe+0x{offset:x}', 0)


def main():
    p = c.parser(__doc__)
    p.add_argument('map')
    p.add_argument('address', nargs='+')
    o = p.parse_args()
    m = Map(o.map)
    for a in o.address:
        v = int(a.removeprefix('exe+'), 16)
        name, far = m.name(v if a.startswith('exe+') else v - m.base)
        print(f'{a}  {name}+0x{far:x}')


if __name__ == '__main__':
    c.main(main)
