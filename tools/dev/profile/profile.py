"""Makes a new compiler profile: a recording of which code runs most, with which the linker makes the game a few percent faster.

  py tools/dev/testbuild.py game --name count --count                        1. the game that counts (very slow: 4 to 6 instead of 60)
  py tools/dev/profile/profile.py play --save <save disc 1> --save <save 2>  2. plays from each save, walks through areas; 15 to 45 min per save
  py tools/dev/profile/profile.py replay battle=<captures> field=<captures> menu=<captures> title=<captures>
                                                                             3. draws F9 captures: files or folders, 5 to 20 min
  py tools/dev/profile/profile.py merge                                      4. adds the counts up: out/test/profile/shc.pgd
  py build.py --profile out/test/profile/shc.pgd                             5. the faster game

Step 1 must be made from the same sources as step 5: a function that changed since loses its counts (the linker prints how much of the profile it
could use; 97 to 99% is good). A large change of the drawing code or of the VU1 code is worth a new recording. The linker finds the counts by the output path
of each object: build in the same folder, or give the object its old marks with profile/samename.py.
Everything lies in out/test/profile/: play/*.pgc and replay/*/*.pgc are the counts. Delete them after step 1 was made again.
The .pgd holds names and counts of the translated game code: do not put it into the repository."""
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path
sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parents[1] / 'run')]
import common as c
import jump
import pad
import testbuild

HOME = c.TEST / 'profile'
COUNT = c.TEST / 'bin/SHC-count.exe'
WANT = dict(battle=40.0, field=80.0, title=5.0, menu=3.0)  # thousand million counted instructions from all captures of a kind together
PACKETS = dict(title=1500)  # the title screen repeats itself
AREAS = ['MS_09_U', 'SM_30_U', 'PA_06_U', 'FU_17_U', 'GI_01_N', 'RO_15_U', 'SK_04_U', 'HE_14_N']


def vc(name):
    return str(Path(c.build.tool(c.options(), 'cl')).parent / f'{name}.exe')


def tool(*args):
    r = subprocess.run(list(map(str, args)), capture_output=True, text=True, errors='replace', env=c.build.vc_env(c.options()))
    return r.returncode, r.stdout + r.stderr


def needed(f, how):
    if not f.exists():
        raise c.Stop(f'{f} is missing: {how}')


def tick(g):
    """The game's own clock: the counting game is so slow that waits go by it."""
    m = re.findall(r'\[frame:rate\] tick=(\d+)', g.text()[-60000:])
    return int(m[-1]) if m else 0


class Play:
    def __init__(self, o, save, number):
        self.o, self.number, self.steps = o, number, 0
        self.g = jump.Jumper(f'profile/run-{number}', COUNT, dict(PS2X_GS_WORKERS='2', PS2X_THREAD_PRIORITY='0', PS2X_PANEL='never') | c.pairs(o.env), disc=o.disc, save=save,
                        pad='wait 1000000\n')
        self.end = time.time() + o.minutes * 60

    def check(self):
        if not self.g.alive():
            raise c.Stop(f'The game ended by itself, see {self.g.log}')
        who = self.g.interrupted()
        if who:
            raise c.Stop(f'{who[0]} was started')
        self.g.show()

    def wait(self, ticks):
        until = tick(self.g) + ticks
        while tick(self.g) < until and time.time() < self.end:
            self.check()
            time.sleep(1)

    def until(self, good, ticks):
        """The state of the field when it fits, or None."""
        end = tick(self.g) + ticks
        while tick(self.g) < end and time.time() < self.end:
            self.check()
            s = self.g.state(10)
            if s and good(s):
                return s
            time.sleep(1)
        return None

    def take(self, step):
        """Writes the counts so far to a file; the counters start again."""
        self.steps += 1
        f = HOME / 'play' / f'{self.number}-{self.steps:02}-{step}.pgc'
        f.parent.mkdir(parents=True, exist_ok=True)
        code, text = tool(vc('pgosweep'), 'SHC-quiet.exe', f)  # the name of the running program, see Game.start
        if not f.exists():
            raise c.Stop('pgosweep took no counts: ' + ' '.join(l for l in text.splitlines() if 'error' in l))
        c.say(f'counts: {f.name}, {f.stat().st_size >> 10} KB (clock {tick(self.g)})')

    def press(self, line, ticks):
        (self.g.folder / 'pad.txt').write_text(line + '\n')
        self.wait(ticks)

    def run(self):
        try:
            self.g.start()
            self.wait(max(0, 900 - tick(self.g)))
            if self.number == 1:
                self.wait(400)  # some of the opening movie
            for line, ticks in [('start 900 0', 110)] * 8 + [('cross 700 0', 200), ('cross 700 0', 200), ('up 500 0', 90), ('cross 700 0', 330), ('cross 700 0', 500)]:
                self.press(line, ticks)
            walk = pad.make(70 + self.number, 4000, True, True).split('\n')[1 + len(pad.SLOW_LOAD):]  # without the part that loads the save
            (self.g.folder / 'pad.txt').write_text('\n'.join(walk))
            self.take('boot')
            self.wait(400)
            self.take('first')
            jump.WATCH = jump.WATCH.replace('every 20 ', 'every 2 ')  # it is that slow
            self.g.probe(jump.WATCH)
            for area in self.o.area or AREAS:
                state = self.until(lambda s: s[1], 1500)
                if not state:
                    c.say(f'cannot jump to {area}: not in the field, or no time left')
                    break
                self.g.jump(state[0], area)
                c.say(f'{area}: ' + ('reached' if self.until(lambda s: s[2] == area, 260) else 'NOT reached'))
                self.wait(320)
                self.take(area)
        finally:
            self.g.kill()


def replay(o):
    needed(COUNT, 'py tools/dev/testbuild.py game --name count --count')
    sys.path.insert(0, str(c.DEV / 'picture'))
    import check
    jobs = queue.Queue()
    for item in o.what:
        kind, eq, place = item.partition('=')
        if kind not in WANT or not eq:
            raise c.Stop(f'{item}: write battle=, field=, menu= or title= before the captures')
        for i, f in enumerate(check.captures([place])):
            for threads in ('8', '2') if i < 3 else ('8',):  # the 2-thread way uses other code; a few are enough
                jobs.put((kind, f, threads))
    settings = {k: v for k, v in c.launcher_settings().items() if k.startswith('PS2X_GS_')}

    def work(n):
        exe = HOME / f'replay-{n}.exe'  # programs of one name share their counters
        shutil.copy(COUNT, exe)
        while True:
            try:
                kind, f, threads = jobs.get_nowait()
            except queue.Empty:
                return
            to = HOME / 'replay' / kind / f'{f.stem}-{threads}'
            shutil.rmtree(to, ignore_errors=True)
            to.mkdir(parents=True)
            env = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | settings | dict(
                PATH=f'{testbuild.BIN};{os.environ["PATH"]}', VCPROFILE_PATH=str(to), PS2X_TRAIN_REPLAY=str(f), PS2X_TRAIN_PACKETS=str(PACKETS.get(kind, '')),
                PS2X_GS_WORKERS=threads, PS2X_GS_VULKAN='')
            t = time.time()
            with open(to / 'out.txt', 'w') as out:
                code = subprocess.run([str(exe)], cwd=to, env=env, stdin=subprocess.DEVNULL, stdout=out, stderr=out, timeout=1800).returncode
            c.say(f'{kind} {f.name}, {threads} threads: code {code}, {len(list(to.glob("*.pgc")))} file(s), {time.time() - t:.0f} s')
    all_ = [threading.Thread(target=work, args=(n,)) for n in range(1, o.at_once + 1)]
    for t in all_:
        t.start()
    for t in all_:
        t.join()


def instructions(pgd):
    m = re.search(r'Dynamic instructions:\s*(\d+)', tool(vc('pgomgr'), '/summary', pgd)[1])
    return int(m[1]) / 1e9 if m else 0.0


def merge(o):
    empty, result = HOME / 'empty.pgd', HOME / 'shc.pgd'
    needed(empty, 'py tools/dev/testbuild.py game --name count --count')
    want = dict(WANT) | {k: float(v) for k, _, v in (x.partition('=') for x in o.what)}
    shutil.copy(empty, result)
    last = 0.0

    def add(f, weight):
        nonlocal last
        code, text = tool(vc('pgomgr'), f'/merge:{weight}', f, result)
        now = instructions(result)
        print(f'{f.relative_to(HOME)} x{weight}: +{now - last:.1f} ' + ' '.join(l[:150] for l in text.splitlines() if 'error' in l.lower() or 'warn' in l.lower()), flush=True)
        last = now
    boot = False
    for f in sorted((HOME / 'play').glob('*.pgc')):
        if f.name.endswith('-boot.pgc'):  # starting is the same in every run: one is enough
            if boot:
                continue
            boot = True
        add(f, 1)
    counts, one = sorted((HOME / 'replay').glob('*/*/*.pgc')), HOME / 'one.pgd'
    number = {k: sum(f.parts[-3] == k for f in counts) for k in WANT}
    for f in counts:
        shutil.copy(empty, one)
        tool(vc('pgomgr'), '/merge', f, one)
        kind = f.parts[-3]
        add(f, max(1, round(want[kind] / number[kind] / max(instructions(one), 1e-3))))
    one.unlink(missing_ok=True)
    if not last:
        raise c.Stop(f'No counts in {HOME}: run "play" and "replay" first.')
    print(f'{result}: {result.stat().st_size / 1e6:.1f} MB, {last:.0f} thousand million instructions. Now: py build.py --profile "{result}"')


def main():
    p = c.parser(__doc__)
    p.add_argument('step', choices=('play', 'replay', 'merge'))
    p.add_argument('what', nargs='*', help='replay: kind=place of captures; merge: kind=weight (default ' + ' '.join(f'{k}={v:.0f}' for k, v in WANT.items()) + ')')
    p.add_argument('--save', action='append', metavar='FILE', help='play: once per run')
    p.add_argument('--disc', type=int, choices=(1, 2), default=1)
    p.add_argument('--area', action='append', help='play: other areas to visit')
    p.add_argument('--minutes', type=float, default=45, help='play: at most per run')
    p.add_argument('--env', action='append', metavar='A=1;B=2')
    p.add_argument('--at-once', type=int, default=2, help='replay: programs side by side')
    o = p.parse_args()
    if o.step == 'play':
        needed(COUNT, 'py tools/dev/testbuild.py game --name count --count')
        if not o.save:
            raise c.Stop('--save is needed')
        n = len({f.name.split('-')[0] for f in (HOME / 'play').glob('*.pgc')})
        for i, save in enumerate(o.save):
            Play(o, save, n + i + 1).run()
    else:
        globals()[o.step](o)


if __name__ == '__main__':
    c.main(main)
