"""Sends a running game from area to area (used by tour.py and compare.py; nothing to run here).

The live probe (src/ps2xRuntime/src/lib/live_probe.h) prints the state of the field four times a second or so, and writes the
name of the next area into the place where the game's own doors write it. That works only in the field: not in battles, menus and talks."""
import os
import re
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

# [43ff34] = the field object; +0x9a8 the jump flag, +0x174.. what goes on; [43fe2c]+0x64 the name of the area
WATCH = 'every 20 max 99999999 w:43ff34 w:[43ff34]+0x9a8 x16:[43ff34]+0x174 s:[43fe2c]+0x64\n'
LINE = re.compile(r'w:43ff34=([0-9a-f]{8}) w:\[43ff34\]\+0x9a8=([0-9a-f]{8}) x16:\[43ff34\]\+0x174=([0-9a-f.]+) s:\[43fe2c\]\+0x64="([^"]*)"')


class Jumper(c.Game):
    def boot(self):
        """Starts the game, waits until the save is loaded and the field is there."""
        self.start()
        time.sleep(70)
        self.probe(WATCH)
        time.sleep(8)
        if not self.alive():
            raise c.Stop(f'The game ended while loading the save. Log: {self.log}')

    def quiet(self):
        """Seconds since the game last did a frame of the field."""
        try:
            return time.time() - os.stat(self.folder / 'probe.log').st_mtime
        except OSError:
            return 0

    def state(self, age=4):
        """(field object, can jump now, area) or None"""
        if self.quiet() > age:
            return None
        text = (self.folder / 'probe.log').read_bytes()[-4000:].decode('latin1')
        m = None
        for m in LINE.finditer(text):
            pass
        if not m:
            return None
        field, w = int(m[1], 16), [int(x, 16) for x in m[3].split('.')]
        b178, b179, b17d, b17e = w[1] & 255, w[1] >> 8 & 255, w[2] >> 8 & 255, w[2] >> 16 & 255
        free = field != 0 and int(m[2], 16) & 255 == 0 and b17e == 0 and not b178 & 3 and not b179 & 1 and b17d not in (1, 2)
        return field, free, m[4]

    def wait_free(self, seconds):
        t = time.time()
        while time.time() - t < seconds and self.alive():
            s = self.state()
            if s and s[1]:
                return s
            time.sleep(0.5)
        return None

    def jump(self, field, area):
        n = area.encode().ljust(8, b'\0')
        self.probe(f'poke32 {field + 0x998:x} {int.from_bytes(n[:4], "little"):x}\npoke32 {field + 0x99c:x} {int.from_bytes(n[4:], "little"):x}\n'
                   f'poke8 {field + 0x2a:x} 0\npoke8 {field + 0x2b:x} 0\npoke8 {field + 0x17c:x} 1\npoke8 {field + 0x9a8:x} 10\n' + WATCH)


def read_list(path):
    b = Path(path).read_bytes()
    text = b.decode('utf-16' if b[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8-sig')  # ">" in Windows PowerShell 5 writes UTF-16
    a = [l.strip().upper() for l in text.splitlines() if l.strip() and not l.startswith('#')]
    wrong = [x for x in a if not re.fullmatch(r'[A-Z0-9_]{4,8}', x)]
    if not a or wrong:
        raise c.Stop(f'{path}: not a list of areas {wrong[:3]}. Make one with run/areas.py')
    return a
