"""Missing entry points: game code that is only reached through a pointer or from another program file and has no function in the translation.
The most common cause of a new freeze ("[guest-branch:missing-target]" in the log).

  py tools/dev/debug/entries.py                    all four program files: addresses that something points at and that have no entry
  py tools/dev/debug/entries.py --at 513600        what is at the address from a log line, and the line for config/*.toml

An address counts when a call, a constant or a number in the data points at it and it stands right after an unconditional jump, so that the code
before it cannot run into it. Not every hit is a function: look at it (debug/disasm.py), then add the printed line to the file it names, run
build.py and this tool again. tools/recomp/entrycheck.py checks the opposite: that every address in the function tables has its entry.
Takes one to three minutes. Exit code 1 = something new was found. Needs out/disc and out/gen/game (py build.py --only disc, --only gen)."""
import re
import struct
import sys
from pathlib import Path
sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
import common as c
import disasm

CODE_END = 0x416F80  # of the main program; its data follows
# Looked at on 2026-12-31 and harmless: parts of library functions that C++ replaces (cases of their jump tables), start code, empty space.
KNOWN = {0x200000, 0x200004, 0x201284, 0x2012BC, 0x20130C, 0x201344, 0x201378, 0x20C2EC, 0x20C370, 0x20C37C, 0x20C384, 0x20C440, 0x20C500, 0x20C5F0,
         0x20C6C0, 0x20C70C, 0x20C7B0, 0x20C7F8, 0x293128}
TOML = {'main': 'main_entries.toml', 'OPENING': 'OPENING.toml', 'FIELD': 'FIELD.toml', 'BATTLE': 'BATTLE.toml'}


class Program:
    def __init__(self, name):
        self.name = name
        self.base, self.data = disasm.program(name)
        self.words = struct.unpack(f'<{len(self.data) // 4}I', self.data[:len(self.data) & ~3])
        if name == 'main':
            self.code, self.numbers = [(self.base, CODE_END)], (CODE_END, self.base + len(self.data))
        else:  # header: number, load address, sizes of code, data, zeros; table of the static constructors
            _, _, _, text, data, _, first, last = struct.unpack_from('<8I', self.data, 0)
            start = self.base + 0x40
            self.code, self.numbers = [(start, start + text)], (start + text, start + text + data)
            self.constructors = {self.word(a) for a in range(first, last, 4)}
            if self.constructors:
                self.code.append((min(self.constructors), first))

    def word(self, a):
        return self.words[(a - self.base) // 4]

    def is_code(self, a):
        return a % 4 == 0 and any(low <= a < high for low, high in self.code)

    def points_at(self):
        """Every address this file calls, builds from two halves or holds as a number."""
        out = set(self.words[(self.numbers[0] - self.base) // 4:(self.numbers[1] - self.base) // 4])
        for low, high in self.code:
            upper = {}
            for i, x in enumerate(self.words[(low - self.base) // 4:(high - self.base) // 4]):
                op, rs, rt, im = x >> 26, x >> 21 & 31, x >> 16 & 31, x & 0xFFFF
                if op == 3:
                    out.add((x & 0x3FFFFFF) << 2)
                elif op == 15:
                    upper[rt] = im << 16, i
                elif op in (9, 13) and rs in upper and i - upper[rs][1] < 16:
                    out.add((upper[rs][0] + (im - 0x10000 if op == 9 and im & 0x8000 else im)) & 0xFFFFFFFF)
        return out

    def after_jump(self, a):
        """Does it stand after an unconditional jump and its delay slot (and zeros)?"""
        low = next(x for x, y in self.code if x <= a < y)

        def jump(x):
            return x >> 26 == 2 or (x >> 26 == 0 and x & 63 == 8) or x >> 16 in (0x1000, 0x0401)
        p = a - 4
        while p >= low and self.word(p) == 0:
            p -= 4
        return p < low or (jump(self.word(p)) and p + 4 < a) or (p - 4 >= low and jump(self.word(p - 4)))

    def labels(self):
        """Every target of a branch: places inside of functions, normally."""
        out = set()
        for low, high in self.code:
            for a in range(low, high, 4):
                x = self.word(a)
                if x >> 26 in (4, 5, 6, 7, 20, 21, 22, 23) or (x >> 26 == 1 and x >> 16 & 31 in (0, 1, 2, 3)) or (x >> 26 in (17, 18) and x >> 21 & 31 == 8):
                    out.add(a + 4 + 4 * ((x & 0xFFFF) - (x << 1 & 0x10000)))
        return out

    def thunks(self):
        """C++ jump functions: j <function> with a change of $a0 beside it."""
        return {a for low, high in self.code for a in range(low, high - 4, 4) if self.word(a) >> 26 == 2 and self.word(a + 4) >> 16 == 0x2484}

    def entries(self):
        """{address: file} of what the translation can be entered at."""
        folder = c.OUT / 'gen/game'
        files = [*folder.glob('sub_*.cpp'), *folder.glob('entry_*.cpp'), *folder.glob('zz_ovl_ZMAIN_*.cpp')] if self.name == 'main' else [*folder.glob(f'zz_ovl_{self.name}_*.cpp')]
        if not files:
            raise c.Stop(f'{folder} holds no translation: py build.py --only gen')
        out = {}
        for f in files:
            m = re.search(r'sub_([0-9A-F]{8})_', f.name)
            if m:
                out[int(m[1], 16)] = f.name
            text = f.read_text(encoding='latin1')
            for x in re.findall(r'case 0x([0-9a-fA-F]+)u:|\bentry_([0-9a-f]+)_0x([0-9a-f]+)\b', text):
                for y in filter(None, x):
                    out.setdefault(int(y, 16), f.name)
        return out


def line(name, a):
    return f'"ovl{"call" if name == "main" else "_entry"}_{a:08X}@0x{a:08X}"'


def main():
    p = c.parser(__doc__)
    p.add_argument('--at', metavar='ADDRESS')
    o = p.parse_args()
    all_ = [Program(n) for n in disasm.PROGRAMS]
    if o.at:
        a = int(o.at, 16)
        for x in all_:
            if x.is_code(a):
                have = x.entries()
                below = max((k for k in have if k <= a), default=None)
                state = 'has an entry' if a in have else 'has NO entry'
                print(f'{x.name}: {a:x} is code and {state}; it lies in {have.get(below, "?")}')
                if a not in have:
                    print(f'  {"after a jump: the start of a function" if x.after_jump(a) else "NOT after a jump: the code before it runs into it, look at the caller first"}'
                          f'\n  for config/{TOML[x.name]}: {line(x.name, a)}')
        return
    total, main_points = 0, all_[0].points_at()
    points = set().union(*(x.points_at() for x in all_))
    for x in all_:
        have = x.entries()
        # an overlay is called by itself and by the main program; the main program by everybody
        found = (points if x.name == 'main' else main_points | x.points_at() | x.constructors)
        missing = sorted(a for a in found if x.is_code(a) and a not in have and x.after_jump(a) and not (x.name == 'main' and a in KNOWN))
        thunks = sorted(a for a in x.thunks() - set(have) - set(missing) if x.after_jump(a))
        labels = x.labels()
        inside = [a for a in missing if a in labels]
        likely = [a for a in missing if a not in labels] + thunks
        total += len(likely)
        print(f'{x.name}: {len(have)} entries; missing: {len(likely)}, {len(thunks)} of them jump functions; {len(inside)} more are the target of a branch, '
              'so probably only places inside of a function', flush=True)
        for a in likely:
            print(f'  {line(x.name, a)},  in config/{TOML[x.name]}')
        if inside:
            print('  inside: ' + ' '.join(f'{a:x}' for a in inside))
    return 1 if total else 0


if __name__ == '__main__':
    c.main(main)
