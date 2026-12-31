"""Makes a pad script with random play (and is used by play.py, tour.py): loads the last save, then walks, talks, opens menus.

  py tools/dev/run/pad.py 7 600 out/test/random.txt          seed 7, about 600 seconds
  py tools/dev/run/pad.py 7 600 out/test/random.txt --roam   mostly walking, menus are left at once
  --slow: longer presses and waits, for a build that runs far below full speed (compiler profile)
The same seed gives the same input. One line = "button [+button] <ms down> <ms up>", "wait <ms>" or "repeat <n> button ...";
the game reads the file again when it changes."""
import random
import re
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

SLOW_LOAD = ['wait 125000', 'repeat 3 start 1000 6000', 'cross 1000 14000', 'cross 1000 14000', 'up 1000 5000', 'cross 1000 60000', 'cross 1000 40000']
RING = ['up', 'up+right', 'right', 'down+right', 'down', 'down+left', 'left', 'up+left']


def slower(line):
    m = re.fullmatch(r'(repeat \d+ )?(\S+) (\d+)( \d+)?', line)
    if not m:
        return line
    down, up = int(m[3]) * (3 if m[4] else 1), f' {int(m[4]) * 2}' if m[4] else ''
    return f'{m[1] or ""}{m[2]} {max(down, 450) if m[4] and int(m[3]) else down}{up}'


def make(seed, secs, roam=False, slow=False):
    r, out = random.Random(seed), []
    t = main = left = step = 0
    while t < secs * 1000:
        x = r.random()
        if roam:  # mostly walking
            step += 1
            if step % 10 == 0:
                out.append('repeat 5 circle 100 400')
                t += 2500
            x = 0.3 if x < 0.64 else 0.6 if x < 0.87 else 0.8 if x < 0.90 else 0.88 if x < 0.905 else 0.92 if x < 0.95 else 0.96 if x < 0.955 else 0.98
        if x < 0.55:  # keeps going one way for a while, turning a little at walls, then picks another
            if left <= 0:
                main, left = r.randrange(8), r.randint(4, 14)
            left -= 1
            down, up, button = r.randint(600, 4000), 0, RING[(main + r.choice([0, 0, 0, 0, 1, -1, 2, -2])) % 8]
        elif x < 0.78:
            n = r.randint(1, 6)
            out += [f'cross 100 {r.randint(120, 900)}' for _ in range(n)]
            t += n * 600
            continue
        elif x < 0.86:
            down, up, button = 100, r.randint(200, 800), 'circle'
        elif x < 0.90:
            down, up, button = 100, r.randint(800, 2500), 'triangle'
        elif x < 0.94:
            down, up, button = 100, r.randint(200, 900), r.choice(['square', 'l1', 'r1', 'l2', 'r2', 'l3', 'r3'])
        elif x < 0.97:
            down, up, button = 100, r.randint(400, 1500), r.choice(['start', 'select'])
        else:
            down, up, button = 0, r.randint(1000, 4000), None
        out.append(f'{button} {down} {up}' if button else f'wait {up}')
        t += down + up
        if button == 'start':  # out of the pause again
            out.append('start 120 900')
            t += 1000
        if button == 'triangle':  # looks around in the menu, then leaves it
            for _ in range(0 if roam else r.randint(0, 10)):
                out.append(f'{r.choice(["up", "down", "down", "left", "right", "cross", "cross"])} 100 {r.randint(200, 600)}')
                t += 500
            out.append('repeat 6 circle 100 450')
            t += 3300
    if slow:
        out = [slower(l) for l in out]
    return f'# random play, seed {seed}\n' + ('\n'.join(SLOW_LOAD) + '\n' if slow else c.LOAD) + '\n'.join(out) + '\n'


def main():
    p = c.parser(__doc__)
    p.add_argument('seed', type=int)
    p.add_argument('seconds', type=int)
    p.add_argument('out')
    p.add_argument('--roam', action='store_true')
    p.add_argument('--slow', action='store_true')
    o = p.parse_args()
    Path(o.out).parent.mkdir(parents=True, exist_ok=True)
    Path(o.out).write_text(make(o.seed, o.seconds, o.roam, o.slow))


if __name__ == '__main__':
    c.main(main)
