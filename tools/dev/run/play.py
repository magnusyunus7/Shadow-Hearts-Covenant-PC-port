"""Plays the game by itself, muted and in the background, and says how it went. Everything goes to out/test/<tag>/.

  py tools/dev/run/play.py --save <SH2-003> --random 7 --secs 240 --shots 30     random play from a save (the usual soak test)
  py tools/dev/run/play.py --save <SH2-003> --save <SH2-005> --random 7          one run per save; exit code 1 if one had a problem
  py tools/dev/run/play.py --save <save> --pad tools/dev/run/pads/talk.pad       play a story scene (see run/save.py)
  py tools/dev/run/play.py --save <save> --disc 2 --pad tools/dev/run/pads/final-boss.pad --secs 330     walk into the final boss
  py tools/dev/run/play.py --save <save> --secs 0                                load the save and leave the game running for you
  py tools/dev/run/play.py --save <save> --random 7 --f9 60 --f9 90              F9 captures after 60 and 90 s
  py tools/dev/run/play.py --random 7 --env "PS2X_GS_EDGE=0;PS2X_VU1_AOT=0"      other settings (docs/dev lists them)

Summary: vblanks/s 60 = full speed; "errors" are bad lines in the log; "standstill" = no new picture although the game runs.
The save is copied four times to a card of its own, your card is not touched. The run stops when you start a game yourself."""
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c
import pad


def one(o, save, tag):
    script = Path(o.pad).read_text() if o.pad else pad.make(o.random, max(o.secs, 60), o.roam, o.slow) if o.random is not None else c.LOAD if save else ''
    g = c.Game(tag, o.exe, c.pairs(o.env), o.sound, o.disc, save, script)
    if o.dry_run:
        g.folder.mkdir(parents=True, exist_ok=True)
        env = g.settings()
        print(f'{g.exe} "{c.disc_folder(1) / "SLUS_210.41"}"\nin {g.folder}, save {save}')
        print('\n'.join(f'{k}={v}' for k, v in sorted(env.items()) if k.startswith('PS2X_')))
        return True
    g.start()
    c.say(f'{tag}: running, process {g.pid}, log {g.log}')
    if not o.secs:
        print('It keeps running. Close its window when you are done.')
        return True
    f9, n, shots, memory, ended, stopped = sorted(o.f9), 0, 0, [], False, ''
    try:
        while (t := time.time() - g.t0) < o.secs:
            time.sleep(1)
            if not g.alive():
                ended = True
                break
            n += 1
            if n % 5 == 0:
                g.show()
                who = g.interrupted()
                if who:
                    stopped = f'{who[0]} was started'
                    break
            if f9 and t >= f9[0]:
                f9.pop(0)
                c.press(g.pid, 9)
            if n % 10 == 0:
                memory.append(g.memory())
            if o.shots and t > (shots + 1) * o.shots:
                shots += 1
                g.shot(f'shot-{shots:03}')
    finally:
        g.kill()
    text = g.text()
    bad = c.bad_lines(text)
    late = memory[len(memory) // 3:] or [0]
    c.say(f'{tag}: ' + ('*** THE PROGRAM ENDED BY ITSELF *** ' if ended else '') + c.summary(text, o.secs if not ended and not stopped else None) +
          f' | memory {late[0]} -> {late[-1]} MB, most {max(late)}')
    for l in bad[:5]:
        print('   ', l[:200])
    for l in [l for l in text.splitlines() if '[draw-guard]' in l or '[model-guard]' in l][:5]:
        print('   ', l[:200])
    if stopped:
        raise c.Stop(stopped)
    return not (ended or bad or c.standstill(text)[1] >= 20)


def main():
    p = c.parser(__doc__)
    c.game_options(p, save=False)
    p.add_argument('--save', action='append', metavar='FILE', help='save to load (it is copied); several times for several runs')
    p.add_argument('--random', type=int, metavar='SEED', help='random input; the same number gives the same input')
    p.add_argument('--roam', action='store_true', help='random input that mostly walks')
    p.add_argument('--slow', action='store_true', help='random input with long presses, for a very slow build')
    p.add_argument('--pad', metavar='FILE', help='play this pad script')
    p.add_argument('--secs', type=int, default=240, metavar='N', help='length (default 240; 0 = leave it running)')
    p.add_argument('--shots', type=int, metavar='N', help='a picture of the window every N seconds')
    p.add_argument('--f9', type=int, action='append', default=[], metavar='SEC', help='make an F9 capture after so many seconds')
    p.add_argument('--dry-run', action='store_true', help='only show what would be started')
    o = p.parse_args()
    good = True
    for i, save in enumerate(o.save or [None]):
        tag = (o.tag or 'play') + (f'-{i + 1}' if len(o.save or ()) > 1 else '')
        good &= one(o, save, tag)
    return 0 if good else 1


if __name__ == '__main__':
    c.main(main)
