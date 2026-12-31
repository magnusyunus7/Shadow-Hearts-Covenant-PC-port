"""Compares two builds, or two settings of one build: speed and processor cycles per picture, thread by thread.

  py tools/dev/run/compare.py out/test/areas4.txt --save <save> --a old/SHC.exe --b out/link/SHC.exe
  py tools/dev/run/compare.py out/test/areas4.txt --save <save> --a out/link/SHC.exe --b "out/link/SHC.exe+PS2X_GS_EDGE=0" --busy 6
  py tools/dev/run/compare.py --pad tools/dev/run/pads/final-boss.pad --start 130 --secs 120 --save <save> --disc 2 --a A.exe --b B.exe
  py tools/dev/run/compare.py out/test/areas4.txt --save <save> --a out/link/SHC-ab.exe --switch --rounds 10

A side is <exe> or <exe>+NAME=value;NAME=value. The games run one after another in the --order ABBA: only numbers from such a
turn may be compared, a PC gets slower and faster over the day. In each area the hero stands still, 12.5 s are measured.
  --busy N   N busy programs beside the game: differences in speed show only when the processor is short; at 60 look at the cycles
  --pad      a pad script instead of areas (a fight, a scene), measured from --start for --secs seconds. A fight never runs the
             same way twice: take several turns (--order ABBAABBA) or --switch
  --switch   one game, a build made with a switch in the program (LEAN_AB or CMDPOOL_AB, see testbuild.py game --define): B =
             the file ab-off.txt exists in the game's folder; it changes every 5 s in random order. The most exact way
Negative numbers = B needs less. Differences below about 2% are noise unless many turns say the same."""
import collections
import os
import random
import statistics as st
import subprocess
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c
import jump

BUSY = '''
import time, random, sys, threading
threading.Thread(target=lambda: (sys.stdin.read(), __import__("os")._exit(0)), daemon=True).start()
r = random.Random(int(sys.argv[1])); x = 0
while 1:
    t = time.perf_counter() + r.uniform(.005, .06)
    while time.perf_counter() < t: x = (x * 7 + 1) & 0xffffff
    time.sleep(r.uniform(.001, .015))
'''


def measure(g, secs):
    """{thread or value: million cycles per picture}, plus pictures/s, vblanks/s and the processor use of other programs"""
    g.new_text()
    a, l0 = c.threads(g.pid), c.cpu(g.pid)
    time.sleep(secs)
    b, l1 = c.threads(g.pid), c.cpu(g.pid)
    rate, d = c.rates(g.new_text()), l1[2] - l0[2]
    if not rate or not g.alive():
        return None
    pictures = st.mean(x for x, _ in rate)
    out = collections.Counter()
    for tid, (name, cycles) in b.items():
        out[name] += (cycles - a.get(tid, (name, 0))[1]) / d / max(pictures, 1)
    out['ALL'] = sum(out.values())
    return dict(out) | {'pictures/s': pictures, 'vblanks/s': st.mean(y for _, y in rate), 'other programs': ((l1[0] - l0[0]) - (l1[1] - l0[1])) / d}


def show(who, place, m):
    top = ' '.join(f'{n[:14]} {v:.1f}' for n, v in sorted(m.items(), key=lambda x: -x[1]) if n not in ('pictures/s', 'vblanks/s', 'other programs'))
    c.say(f'{who} {place}: pictures {m["pictures/s"]:.1f} vblanks {m["vblanks/s"]:.1f} other programs {m["other programs"]:.1f} cores | million cycles per picture: {top[:200]}')


def table(results):
    """results: {place: {'A': [measure], 'B': [measure]}}"""
    weight = collections.Counter()
    for r in results.values():
        for m in r['A'] + r['B']:
            weight.update(m)
    print(f'{"":16}{"B against A":>12}{"+-":>6}{"A":>9}{"B":>9}   per place in %')
    for n, _ in weight.most_common(18):
        rows = []
        for place, r in results.items():
            a, b = [m[n] for m in r['A'] if n in m], [m[n] for m in r['B'] if n in m]
            if a and b and st.median(a) > 0.05:
                rows.append((st.median(b) / st.median(a), place, st.median(a), st.median(b)))
        if rows:
            q = [x[0] for x in rows]
            error = 100 * st.stdev(q) / len(q) ** 0.5 if len(q) > 1 else 0
            print(f'{n[:16]:16}{(st.mean(q) - 1) * 100:+11.1f}%{error:6.1f}{st.mean(x[2] for x in rows):9.2f}{st.mean(x[3] for x in rows):9.2f}   ' +
                  ' '.join(f'{p[:7]} {(x - 1) * 100:+.0f}' for x, p, _, _ in rows))


def side(text):
    exe, _, env = text.partition('+')
    return exe, c.pairs([env])


def go_to(g, area):
    s = g.wait_free(40)
    if not s:
        c.say(f'{area}: cannot jump')
        return False
    g.jump(s[0], area)
    t = time.time()
    while time.time() - t < 20 and not ((s := g.state()) and s[2] == area):
        time.sleep(0.5)
    time.sleep(7)
    return True


def switching(o, g, areas, results):
    off, r = g.folder / 'ab-off.txt', random.Random(1)
    off.unlink(missing_ok=True)
    if o.pad:
        g.start()
        time.sleep(o.start)
    else:
        g.boot()
    try:
        for place in areas:
            if not o.pad and not go_to(g, place):
                continue
            for _ in range(o.rounds):
                for k in r.sample('AB', 2):
                    off.touch() if k == 'B' else off.unlink(missing_ok=True)
                    time.sleep(0.3)
                    m = measure(g, 10.2)  # two speed lines, one of them is wholly of this half
                    if g.interrupted() or not g.alive():
                        return
                    if m:
                        results[place][k].append(m)
    finally:
        off.unlink(missing_ok=True)


def main():
    p = c.parser(__doc__)
    p.add_argument('areas', nargs='?', help='file with a few areas, from run/areas.py')
    c.game_options(p)
    p.add_argument('--a', required=True, metavar='EXE[+A=1]')
    p.add_argument('--b', metavar='EXE[+A=1]')
    p.add_argument('--order', default='ABBA')
    p.add_argument('--busy', type=int, default=0, metavar='N')
    p.add_argument('--pad', metavar='FILE')
    p.add_argument('--start', type=int, default=60)
    p.add_argument('--secs', type=float, default=12.5)
    p.add_argument('--switch', action='store_true')
    p.add_argument('--rounds', type=int, default=6)
    o = p.parse_args()
    if bool(o.areas) == bool(o.pad) or not o.save or bool(o.b) == o.switch or set(o.order) - set('AB'):
        p.error('needed: --save, a list of areas or --pad, and --b or --switch')
    areas = [Path(o.pad).stem] if o.pad else jump.read_list(o.areas)
    text = Path(o.pad).read_text() if o.pad else c.LOAD
    sides = {'A': side(o.a), 'B': side(o.b or o.a)}
    results = collections.defaultdict(lambda: {'A': [], 'B': []})
    busy = [subprocess.Popen([sys.executable, '-I', '-c', BUSY, str(i)], stdin=subprocess.PIPE) for i in range(o.busy)]
    g = None
    try:
        if o.switch:
            g = jump.Jumper(o.tag or 'compare', sides['A'][0], c.pairs(o.env) | sides['A'][1], o.sound, o.disc, o.save, text)
            switching(o, g, areas, results)
        else:
            for k in o.order:
                exe, env = sides[k]
                g = jump.Jumper(o.tag or 'compare', exe, c.pairs(o.env) | env, o.sound, o.disc, o.save, text)
                if o.pad:
                    g.start()
                    time.sleep(o.start)
                else:
                    g.boot()
                for place in areas:
                    if g.interrupted():
                        raise c.Stop(f'{g.interrupted()[0]} was started')
                    if not o.pad and not go_to(g, place):
                        continue
                    m = measure(g, o.secs)
                    if m:
                        results[place][k].append(m)
                        show(k, place, m)
                    else:
                        c.say(f'{k} {place}: no pictures')
                g.kill()
                os.replace(g.log, g.folder / f'run-{len(list(g.folder.glob("run-*.log"))) + 1}-{k}.log')
    finally:
        if g:
            g.kill()
        for b in busy:
            b.stdin.close()
        if any(r['A'] and r['B'] for r in results.values()):
            print(f'A = {o.a}\nB = {o.b or "the same with ab-off.txt"}\nMillion processor cycles per picture:')
            table(results)
    return 0


if __name__ == '__main__':
    c.main(main)
