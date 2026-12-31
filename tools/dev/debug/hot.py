"""Which functions take the time? Reads a record of the profiler inside the game.

  py tools/dev/run/play.py --save <save> --secs 120 --env PS2X_PROFILE=prof.txt       makes the record (in the folder of the run)
  py tools/dev/debug/hot.py out/link/SHC.map out/test/play/prof.txt                    how busy each thread is, for every 10 seconds
  py tools/dev/debug/hot.py out/link/SHC.map out/test/play/prof.txt --thread game --from 5 --to 12       the functions of one thread

"self" = the time in the function itself, "with calls" = with everything it calls."""
import collections
import re
import sys
from pathlib import Path
sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
import common as c
import symbols

WAITING = ('ntdll', 'KERNELBASE', 'kernel32', 'win32u')


def main():
    p = c.parser(__doc__)
    p.add_argument('map')
    p.add_argument('record')
    p.add_argument('--thread')
    p.add_argument('--from', dest='low', type=int, default=1)
    p.add_argument('--to', dest='high', type=int, default=10 ** 9)
    p.add_argument('--lines', type=int, default=30)
    o = p.parse_args()
    if not Path(o.record).is_file():
        raise c.Stop(f'{o.record} does not exist')
    m, own, with_calls = symbols.Map(o.map), collections.Counter(), collections.Counter()
    share, interval, thread = collections.defaultdict(lambda: [0, 0]), 0, ''

    def name(x):
        return m.name(int(x[4:], 16))[0] if x.startswith('exe+') else x.split('+')[0]
    for l in open(o.record, errors='replace'):
        head = re.match(r'== interval (\d+) thread=(\S+)', l)
        if head:
            interval, thread = int(head[1]), head[2]
            continue
        r = re.match(r'(\d+) (\S+) \| ?(.*)', l.strip())
        if not r or not o.low <= interval <= o.high:
            continue
        n = int(r[1])
        s = share[interval, thread]
        s[0] += 0 if r[2].startswith(WAITING) else n
        s[1] += n
        if thread == o.thread:
            own[name(r[2])] += n
            for f in {name(x) for x in r[3].split()}:
                with_calls[f] += n
    names = sorted({t for _, t in share})
    if not names:
        raise c.Stop('No samples in this part of the record.')
    if o.thread:
        if o.thread not in names:
            raise c.Stop(f'No thread {o.thread}; there are {", ".join(names)}')
        total = sum(own.values()) or 1
        for title, count in (('self', own), ('with calls', with_calls)):
            print(f'-- {o.thread}, {title} ({total} samples)')
            for f, n in count.most_common(o.lines):
                print(f'{100 * n / total:6.2f}% {f[:150]}')
        return
    print('busy, % of the time\n10 s ' + ' '.join(f'{t[:9]:>9}' for t in names))
    for i in sorted({i for i, _ in share}):
        print(f'{i:4} ' + ' '.join(f'{100 * share[i, t][0] / share[i, t][1]:9.0f}' if share[i, t][1] else ' ' * 8 + '-' for t in names))


if __name__ == '__main__':
    c.main(main)
