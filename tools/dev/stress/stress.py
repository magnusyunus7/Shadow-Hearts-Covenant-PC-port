"""Stress tests of single parts of the drawing code, without the game. Each builds a small program (half a minute) and runs it.

  py tools/dev/stress/stress.py queue                      the command queue: 5 million commands with several settings (3 to 5 minutes)
  py tools/dev/stress/stress.py queue --mistakes           does the test find mistakes? plants 11 of them, one after another
  py tools/dev/stress/stress.py upload                     the threads that write texture uploads: 1 million random jobs, every byte compared
  py tools/dev/stress/stress.py upload --mistakes          the same with a planted mistake
  py tools/dev/stress/stress.py triangles --secs 60        random triangles: the 8-wide code against the plain one
  py tools/dev/stress/stress.py triangles --src ..\\shc-old --secs 300    this checkout's drawing code against another one's
For draws in many threads see picture/lists.py. Exit code 0 = nothing wrong found (with --mistakes: every mistake found)."""
import os
import shutil
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import common as c
import cut
import testbuild

GS = c.ROOT / 'src/ps2xRuntime/src/lib/gs'
WORK = c.TEST / 'stress'
QUEUE = [({'PS2X_GS_QUEUE': '16'}, 1500000, 11, 1), ({'PS2X_GS_QUEUE': '37'}, 600000, 12, 3), ({'PS2X_GS_QUEUE': '256'}, 1000000, 13, 1),
         ({'PS2X_GS_QUEUE': '37', 'PS2X_GS_FRONT_LEAN': '0'}, 400000, 14, 1), ({'PS2X_GS_QUEUE': '37', 'PS2X_GS_CMD_POOL': '0'}, 400000, 15, 2),
         ({'PS2X_GS_QUEUE': '37', 'PS2X_GS_REAP': '0'}, 400000, 16, 1), ({'PS2X_GS_QUEUE': '37'}, 1000000, 17, 1)]


def small(o, source, name, inc, text, add=()):
    """Compiles one program with a cut-out part beside it; None if it does not compile."""
    d = WORK / name
    d.mkdir(parents=True, exist_ok=True)
    (d / inc).write_text(text, encoding='utf-8', newline='\n')
    exe = d / f'{name}.exe'
    exe.unlink(missing_ok=True)
    c.compiler(['cl', '/nologo', '/std:c++20', '/EHsc', '/MD', '/O2', '/arch:AVX2', *add, f'/I{d}', '/Isrc/ps2xRuntime/include', str(c.DEV / 'stress' / source),
                f'/Fo{d}\\', f'/Fe{exe}'], f'Compiling {source}', o)
    return exe


def run(exe, args, env=None, limit=600):
    e = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | (env or {})
    try:
        r = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, errors='replace', env=e, timeout=limit)
    except subprocess.TimeoutExpired:
        return -1, f'still running after {limit} s (a thread waits for ever?)'
    lines = [l for l in r.stdout.splitlines() if l.strip()]
    return r.returncode, lines[-1] if lines else f'no output, code {r.returncode}'


def queue(o):
    text, bad = (GS / 'gs_frontend.cpp').read_text(encoding='utf-8'), 0
    if o.mistakes:
        for n, m in enumerate(cut.MISTAKES, 1):
            exe = small(o, 'queue.cpp', 'queue-bad', 'queue.inc', cut.queue(text, n))
            code, line = run(exe, (200000, 7), {'PS2X_GS_QUEUE': '37'}, 60)
            print(f'{"found" if code else "NOT FOUND"}: {m[0]} | {line[:110]}', flush=True)
            bad += not code
        print(f'{len(cut.MISTAKES) - bad} of {len(cut.MISTAKES)} planted mistakes found')
        return bad
    exe = small(o, 'queue.cpp', 'queue', 'queue.inc', cut.queue(text))
    for env, commands, seed, producers in QUEUE:
        code, line = run(exe, (max(1000, int(commands * o.part)), seed + o.seed - 1, producers), env)
        print(f'{"ok   " if not code else "WRONG"} {" ".join(f"{k}={v}" for k, v in env.items())}: {line}', flush=True)
        bad += code != 0
    return bad


def upload(o):
    text = cut.pool((GS / 'gs_cpu_backend.cpp').read_text(encoding='utf-8'))
    exe = small(o, 'upload.cpp', 'upload-bad' if o.mistakes else 'upload', 'latepool.inc', text, ['/DLATE_SABOTAGE'] if o.mistakes else [])
    code, line = run(exe, (max(1000, int(1000000 * o.part)), o.seed))
    print(('found: ' if code else 'NOT FOUND: ') + line if o.mistakes else ('ok    ' if not code else 'WRONG ') + line)
    return (code == 0) if o.mistakes else (code != 0)


def triangles(o):
    units, link, libs = testbuild.plan()
    WORK.mkdir(parents=True, exist_ok=True)
    exe = WORK / 'triangles.exe'
    include = '/Isrc/ps2xRuntime/include'
    c.compiler(['cl', '/nologo', '/O2', '/MD', '/EHsc', '/std:c++20', include, str(c.DEV / 'stress/triangles.cpp'), f'/Fo{WORK}\\', f'/Fe{exe}'], 'Compiling triangles.cpp', o)
    dlls = []
    for name, src in (('this', None), ('other', o.src)):
        dll = WORK / f'triangles-{name}.dll'
        if name == 'other' and not src:
            shutil.copy(dlls[0], dll)
            dlls.append(dll)
            continue
        o.src, o.define, o.record = src, [], False
        glue = WORK / f'triangles_dll-{name}.obj'
        c.compiler(['cl', '/nologo', '/c', '/O2', '/MD', '/EHsc', '/std:c++20', f'/I{Path(src) / "src/ps2xRuntime/include"}' if src else include, str(c.DEV / 'stress/triangles_dll.cpp'), f'/Fo{glue}'], 'Compiling triangles_dll.cpp', o)
        objects = [x for n, x in zip(testbuild.DRAWING, testbuild.drawing(o, units, 'triangles-' + name)) if 'frontend' not in n]
        testbuild.link_to(o, dll, [glue, *objects, *testbuild.libraries(o, link, libs), 'dbghelp.lib'], ['/DLL', f'/IMPLIB:{dll.with_suffix(".lib")}'])
        dlls.append(dll)
    scalar = dlls[1].read_bytes() == dlls[0].read_bytes()
    print('the plain code against the 8-wide code' if scalar else 'the other checkout against this one', flush=True)
    e = {k: v for k, v in os.environ.items() if not k.startswith('PS2X_')} | dict(PATH=f'{testbuild.BIN};{os.environ["PATH"]}')
    if o.focus:
        e['FOCUS'] = o.focus
    r = subprocess.run([str(exe), str(dlls[1]), str(dlls[0]), str(o.seed), str(o.secs)] + (['scalar'] if scalar else []), env=e, stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL, text=True, errors='replace', timeout=o.secs + 300)
    print('\n'.join(l for l in r.stdout.splitlines() if not l.startswith('[')))  # [...] = log lines of the drawing code
    return r.returncode


def main():
    p = c.parser(__doc__)
    p.add_argument('what', choices=('queue', 'upload', 'triangles'))
    p.add_argument('--mistakes', action='store_true')
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--part', type=float, default=1.0, help='queue, upload: this part of the usual length (0.1 = a quick look)')
    p.add_argument('--secs', type=int, default=60, help='triangles: seconds')
    p.add_argument('--src', metavar='CHECKOUT', help='triangles: compare with the drawing code of this checkout')
    p.add_argument('--focus', choices=('g', 't', 'b'), help='triangles: g glow layers, t 8-bit textures, b near the error bound')
    p.add_argument('--vs')
    o = p.parse_args()
    if o.src:
        o.src = str(Path(o.src).resolve())
    return 1 if globals()[o.what](o) else 0


if __name__ == '__main__':
    c.main(main)
