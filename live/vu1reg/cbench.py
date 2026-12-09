"""cbench.py <fixture> <rounds> <reps> exe...: like tbench.py, but times each run by the CPU time
(user + kernel) of the replay process, which other programs on the machine disturb much less than
wall time. Fixture loading is included (the same for every exe). Min and median seconds."""
import ctypes
import subprocess
import sys
from ctypes import wintypes
from pathlib import Path
from statistics import median

here = Path(__file__).resolve().parent
fixture, rounds, reps = sys.argv[1], sys.argv[2], int(sys.argv[3])
exes = sys.argv[4:]
k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4


def cpu_seconds(handle):
    c, e, kt, ut = (wintypes.FILETIME() for _ in range(4))
    if not k32.GetProcessTimes(handle, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut)):
        raise OSError(ctypes.get_last_error())
    f = lambda t: (t.dwHighDateTime << 32 | t.dwLowDateTime) / 1e7
    return f(kt) + f(ut)


t = {e: [] for e in exes}
inv = {}
for r in range(reps):
    for e in (exes if r % 2 == 0 else exes[::-1]):
        p = subprocess.Popen([str(here / e), fixture, rounds], cwd=here.parent.parent, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, text=True)
        out = p.stdout.read().splitlines()[-1]
        p.wait()
        if p.returncode != 0:
            raise SystemExit(f'{e} exited with {p.returncode}')
        t[e].append(cpu_seconds(int(p._handle)))
        inv.setdefault(e, out.rsplit(' seconds=', 1)[0])
base = exes[0]
for e in exes:
    same = 'same' if inv[e] == inv[base] else 'DIFFERENT'
    print(f'{e:14s} cpu min {min(t[e]):.3f} med {median(t[e]):.3f}  x{min(t[base]) / min(t[e]):.3f} (min) '
          f'x{median(t[base]) / median(t[e]):.3f} (med)  {same}')
