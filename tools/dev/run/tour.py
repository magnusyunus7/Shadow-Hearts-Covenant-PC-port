"""Visits many areas in one game, with random input all the time, and writes one line per area. Finds areas that crash, freeze or are slow.

  py tools/dev/run/areas.py 1 --every 6 > out/test/areas.txt
  py tools/dev/run/tour.py out/test/areas.txt --save <SH2-012 of disc 1>              25 to 30 s per area
  py tools/dev/run/tour.py out/test/areas2.txt --save <a save of disc 2> --disc 2 --tag tour2
  py tools/dev/run/tour.py out/test/areas.txt --save <save> --hunt 500                looks for rare freezes: 500 fast jumps in random
                                                                                      order; a frozen game stays open for debug/look.py
The save must stand in the field, where the hero can walk, and belong to the disc. Results: out/test/<tag>/areas.txt; the same command
again goes on where it stopped (--again: from the start). A slow, frozen or ended area keeps its log and picture. A stuck game is
started again; after two areas in a row that could not be tried the tour stops."""
import random
import shutil
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c
import jump
import pad


def overview(lines):
    good = [l for l in lines if ' REACHED' in l]
    v = [float(x) for l in good for x in l.split(' vblanks ')[1].split(' errors')[0].split()]
    n = lambda key: sum(int(l.split(f' {key} ')[1].split()[0]) for l in lines if f' {key} ' in l)
    trouble = sum('***' in l for l in lines)
    return (f'{len(good)} of {len(lines)} areas reached, vblanks/s mean {sum(v) / max(len(v), 1):.1f} min {min(v, default=0):.0f}, '
            f'errors {n("errors")}, new underruns {n("underruns")}, ended or frozen {trouble}')


def tour(g, o, areas):
    out = g.folder / 'areas.txt'
    g.folder.mkdir(parents=True, exist_ok=True)
    if o.again:
        out.unlink(missing_ok=True)
    lines = out.read_text().splitlines() if out.exists() else []
    done, missed, before = {l.split()[0] for l in lines}, 0, 0

    def note(l):
        lines.append(l)
        c.say(l)
        with open(out, 'a') as f:
            f.write(l + '\n')

    def keep(name):
        shutil.copy(g.log, g.folder / f'{name}.log')
        g.shot(name)

    for area in areas:
        if area in done:
            continue
        for _ in range(2):
            if g.interrupted():
                raise c.Stop(f'{g.interrupted()[0]} was started')
            if not g.alive():
                g.boot()
                before = 0
            s = g.wait_free(60)
            if s:
                break
            c.say(f'{area}: the game cannot jump now, starting it again')
            keep(f'stuck-before-{area}')
            g.kill()
        else:
            note(f'{area} NOT TRIED')
            missed += 1
            if missed == 2:
                raise c.Stop('Two areas in a row could not be tried. Does the save belong to this disc, and does it stand in the field?')
            continue
        missed = 0
        g.new_text()
        a = c.cpu(g.pid)
        g.jump(s[0], area)
        t0, seen = time.time(), None
        while time.time() - t0 < o.secs and g.alive():
            time.sleep(1)
            now = g.state()
            if now and now[2] == area and seen is None:
                seen = time.time() - t0
            if g.interrupted():
                raise c.Stop(f'{g.interrupted()[0]} was started')
        ended, now, text = not g.alive(), g.state(), g.new_text()
        line = f'{area} from {s[2]} ' + (f'REACHED in {seen:.0f} s' if seen is not None else f'not reached, now {now[2] if now else "?"}')
        rate, bad, under = [b for _, b in c.rates(text)], c.bad_lines(text), c.underruns(text) or before
        line += f' vblanks {" ".join(f"{x:.0f}" for x in rate)} errors {len(bad)} underruns {under - before}'
        before = under
        if not ended:
            b = c.cpu(g.pid)
            d = b[2] - a[2]
            line += f' cores game {(b[1] - a[1]) / d:.1f} others {(b[0] - a[0] - b[1] + a[1]) / d:.1f}'
        if ended:
            line += ' *** THE PROGRAM ENDED ***'
        elif now is None:
            line += ' *** NO PICTURES ***'
        note(line)
        for l in bad[:3]:
            print('   ', l[:200])
        if ended or now is None:
            shutil.copy(g.folder / 'probe.log', g.folder / f'bad-{area}.probe.log')
            keep(f'bad-{area}')
            g.kill()
        elif rate and min(rate) < 40:
            keep(f'slow-{area}')
        elif o.shots:
            g.shot(area)
    print(overview(lines))
    print(f'All lines: {out}')
    return 1 if any('***' in l or 'NOT TRIED' in l for l in lines) else 0


def hunt(g, o, areas):
    """Jumps as fast as the game lets it. No new picture for 5 s although the program runs = frozen: it stays open."""
    order, last, n, boots, t0, skip = [], None, 0, 0, time.time(), set()

    def frozen(where):
        g.keep = True
        shutil.copy(g.log, g.folder / 'frozen.log')
        c.say(f'FROZEN {where} after {n} jumps. Process {g.pid} stays open. Now look at it:\n'
              f'  py tools/dev/debug/look.py {g.pid} --threads --ram out/test/frozen.ram --iop out/test/frozen.iop\n'
              f'  py tools/dev/debug/stacks.py {g.pid} {g.exe.with_suffix(".map")}')
        return 3

    while n < o.hunt:
        if g.interrupted():
            raise c.Stop(f'{g.interrupted()[0]} was started')
        if not g.alive():
            if boots:
                c.say('the game ended by itself?')
                shutil.copy(g.log, g.folder / f'ended-{boots}.log')
            g.boot()
            boots += 1
        if not order:
            order = [a for a in areas if a not in skip]
            if not order:
                raise c.Stop('No area is left to jump to.')
            random.shuffle(order)
        t, s = time.time(), None
        while g.alive() and time.time() - t < 8:
            if g.quiet() > 5:
                return frozen(f'after {last}')
            s = g.state(0.6)
            if s and s[1]:
                break
            time.sleep(0.1)
        else:
            if g.alive():
                c.say(f'no jump out of {last}, leaving it out')
                skip.add(last)
                g.kill()
                boots -= 1
            continue
        last = order.pop()
        g.jump(s[0], last)
        n += 1
        t = time.time()
        while time.time() - t < o.dwell and g.alive():
            if g.quiet() > 5:
                return frozen(f'in {last}')
            time.sleep(0.1)
        if n % 25 == 0:
            c.say(f'{n} jumps, {boots} starts, {(time.time() - t0) / 60:.0f} minutes')
    c.say(f'no freeze in {n} jumps')
    return 0


def main():
    p = c.parser(__doc__)
    p.add_argument('areas', help='file with one area per line, from run/areas.py')
    c.game_options(p)
    p.add_argument('--secs', type=float, default=22, help='seconds per area (default 22)')
    p.add_argument('--seed', type=int, help='number of the random input (default: from the clock)')
    p.add_argument('--again', action='store_true', help='forget the results so far')
    p.add_argument('--shots', action='store_true', help='a picture of every area')
    p.add_argument('--hunt', type=int, metavar='N', help='look for freezes with N fast jumps')
    p.add_argument('--dwell', type=float, default=3, help='with --hunt: seconds in each area (default 3)')
    o = p.parse_args()
    areas = jump.read_list(o.areas)
    if not o.save:
        p.error('--save is needed')
    seed = o.seed if o.seed is not None else int(time.time()) % 100000
    print(f'{len(areas)} areas, random input {seed}')
    g = jump.Jumper(o.tag or ('hunt' if o.hunt else 'tour'), o.exe, c.pairs(o.env), o.sound, o.disc, o.save, pad.make(seed, 6000, roam=True))
    g.keep = False
    try:
        return hunt(g, o, areas) if o.hunt else tour(g, o, areas)
    finally:
        if not g.keep:
            g.kill()


if __name__ == '__main__':
    c.main(main)
