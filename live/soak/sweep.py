# sweep.py <tag> <maps file> <exe> <launcher> [seconds per map]: boots once (save copy), then sends the running game from map
# to map with probe pokes, with random pad input all the time. One line per map in sweep-<tag>.txt. Restarts the game when
# it ends or stops showing frames. SWEEP_SEED=<n>: that random input instead of one from the clock. Skips maps already in sweep-<tag>.txt. Stops when the user starts a game.
import os, re, subprocess, sys, time, pathlib, shutil
from pathlib import Path
tag, mapsf, exe, launcher = sys.argv[1:5]
secs = float(sys.argv[5]) if len(sys.argv) > 5 else 22
extra = sys.argv[6] if len(sys.argv) > 6 else ''
A = pathlib.Path(__file__).resolve().parent; W = A.parent; G = W/'vulkan-prototype'/'game'; B = G/'bench'
out = A/f'sweep-{tag}.txt'; pics = A/f'sweep-{tag}'; pics.mkdir(exist_ok=True)
WATCH = 'every 20 max 99999999 w:43ff34 w:[43ff34]+0x9a8 x16:[43ff34]+0x174 s:[43fe2c]+0x64\n'
pid = None; logpos = 0


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def tasks():
    t = subprocess.run(['tasklist', '/fo', 'csv', '/nh'], capture_output=True, text=True, errors='replace').stdout
    return re.findall(r'^"([^"]+)","(\d+)"', t, re.M)


def kill():
    global pid
    if pid:
        subprocess.run(['taskkill', '/F', '/PID', str(pid)], capture_output=True); time.sleep(2)
        for _ in range(30):  # wait until it is gone, or userplays() takes it for the user's game
            if not any(int(p) == pid for _, p in tasks()):
                break
            time.sleep(1)
    pid = None


def userplays():
    return [n for n, p in tasks() if n.lower() == 'cs2.exe' or (n.startswith('ps2Entry') and int(p) != pid)]


def load():
    """processor seconds so far: (all programs, the game, clock)"""
    import ctypes
    from ctypes import wintypes as T
    K = ctypes.WinDLL('kernel32'); K.OpenProcess.restype = T.HANDLE
    K.GetProcessTimes.argtypes = [T.HANDLE] + [ctypes.POINTER(ctypes.c_ulonglong)] * 4; K.CloseHandle.argtypes = [T.HANDLE]
    idle, kern, user = (ctypes.c_ulonglong() for _ in range(3)); K.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kern), ctypes.byref(user))
    g = 0; h = K.OpenProcess(0x1000, False, pid) if pid else None
    if h:
        a, b, k, u = (ctypes.c_ulonglong() for _ in range(4))
        if K.GetProcessTimes(h, ctypes.byref(a), ctypes.byref(b), ctypes.byref(k), ctypes.byref(u)):
            g = k.value + u.value
        K.CloseHandle(h)
    return (kern.value + user.value - idle.value) / 1e7, g / 1e7, time.time()


def probe(text):
    (B/'probe.txt').write_text(text)


def watch():
    """last state: (F, 9a8, bytes 174.., map, age)"""
    p = B/'probe.log'
    try:
        data = p.read_bytes()[-6000:].decode('latin1')
    except OSError:
        return None
    st = os.stat(p).st_mtime
    for line in reversed(data.splitlines()):
        if 'x16:' in line or '43ff34' in line:
            return line, time.time() - st
    return None


def boot():
    global pid, logpos
    card = A/f'card-sweep-{tag}'/'mc0'
    # fresh at every start: the random input can save over it, on the disc change screen too
    card.mkdir(parents=True, exist_ok=True); shutil.copytree(G/'bench'/'card-1211'/'mc0'/'BASLUS-21041-SH2', card/'BASLUS-21041-SH2', dirs_exist_ok=True)
    src = Path(os.environ['SWEEP_SAVE']) if os.environ.get('SWEEP_SAVE') else G/'test-card'/'mc0'/'BASLUS-21041-SH2'/'SH2-012'  # SWEEP_SAVE: another boot save
    dst = card/'BASLUS-21041-SH2'/'SH2-003'
    if src.is_dir():
        shutil.copytree(src, dst, dirs_exist_ok=True)
    else:
        shutil.copy(src, dst)
    pad = A/f'sweep-{tag}.pad.txt'
    if os.environ.get('SWEEP_PAD'): shutil.copy(os.environ['SWEEP_PAD'], pad)
    else: subprocess.run(['py', '-3.11', '-I', str(A/'mkpad.py'), os.environ.get('SWEEP_SEED') or str(int(time.time()) % 100000), '6000', str(pad), 'roam'], check=True)
    probe('')
    (B/'probe.log').write_text('')
    ex = (f'PS2X_EE_TIMER_REALTIME=0;PS2X_GS_PARSTATS=1;PS2X_VU1_KEY_SAMPLE=;PS2X_VU1_AOT_DUMP={A}\\untr-sweep-{tag}.bin;PS2X_GSDUMP={A}\\cap-sweep-{tag}.bin;'
          f'PS2X_VULKAN_MC_ROOT={card};PS2X_PAD_SCRIPT={pad};PS2X_CARD_BACKUP=0' + (';' + extra if extra else ''))
    # Output to a file, not a pipe: the game keeps the pipe open, so run() would never return.
    so = A/f'sweep-{tag}.boot.txt'
    with open(so, 'w') as f:
        subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command',
                        f"& '{W}\\claude-padscript\\bench.ps1' -secs 0 -exe {exe} -launcher {launcher} -extra '{ex}'"],
                       stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    o = so.read_text(errors='replace')
    m = re.search(r'started pid (\d+)', o)
    if not m:
        say('did not start:', o); sys.exit(1)
    pid = int(m.group(1)); logpos = 0
    time.sleep(75); probe(WATCH); time.sleep(8)


def alive():
    return any(int(p) == pid for _, p in tasks())


def newlog():
    global logpos
    try:
        with open(B/'run.log', 'rb') as f:
            f.seek(logpos); d = f.read(); logpos = f.tell()
    except OSError:
        return ''
    return d.decode('latin1')


def shot(name):
    subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(W/'claude-padscript'/'shot.ps1'), '-procId', str(pid), '-out', str(pics/(name + '.png'))], capture_output=True)


LINE = re.compile(r'w:43ff34=([0-9a-f]{8}) w:\[43ff34\]\+0x9a8=([0-9a-f]{8}) x16:\[43ff34\]\+0x174=([0-9a-f.]+) s:\[43fe2c\]\+0x64="([^"]*)"')


def state():
    """(F, can warp, map name) from the newest line, or None"""
    p = B/'probe.log'
    try:
        if time.time() - os.stat(p).st_mtime > 4:
            return None
        data = p.read_bytes()[-4000:].decode('latin1')
    except OSError:
        return None
    m = None
    for m in LINE.finditer(data):
        pass
    if not m:
        return None
    F = int(m.group(1), 16); w = [int(x, 16) for x in m.group(3).split('.')]
    b178, b179, b17d, b17e = w[1] & 255, w[1] >> 8 & 255, w[2] >> 8 & 255, w[2] >> 16 & 255
    ok = F != 0 and int(m.group(2), 16) & 255 == 0 and b17e == 0 and not b178 & 3 and not b179 & 1 and b17d not in (1, 2)
    return F, ok, m.group(4)


def warp(F, name):
    n = name.encode().ljust(8, b'\0')
    probe(f'poke32 {F+0x998:x} {int.from_bytes(n[:4],"little"):x}\npoke32 {F+0x99c:x} {int.from_bytes(n[4:],"little"):x}\n'
          f'poke8 {F+0x2a:x} 0\npoke8 {F+0x2b:x} 0\npoke8 {F+0x17c:x} 1\npoke8 {F+0x9a8:x} 10\n' + WATCH)


ERR = re.compile(r'backend call failed|missing-target|mismatch|abort|exception|draw failed|access violation|unimplemented|device lost|CHECK:', re.I)
FPS = re.compile(r'guest_vblank_per_s=([\d.]+)')


def note(line):
    say(line)
    with open(out, 'a') as f:
        f.write(line + '\n')


todo = [x.strip() for x in open(mapsf) if x.strip()]
done = set() if os.environ.get('SWEEP_REPEAT') else set(x.split()[0] for x in out.read_text().splitlines()) if out.exists() else set()
tries = {}


def main():
    missed = 0
    for name in todo:
        if name in done:
            continue
        for attempt in range(2):
            if userplays():
                kill(); say('USER IS PLAYING, stopping'); sys.exit(1)
            if pid is None or not alive():
                boot()
            t0 = time.time(); st = None
            while time.time() - t0 < 60:
                st = state()
                if st and st[1]:
                    break
                if not alive():
                    break
                time.sleep(0.5)
            if st and st[1] and alive():
                break
            say(f'{name}: the game cannot take a jump (state {st}), starting it again')
            shutil.copy(B/'run.log', pics/f'stuck-before-{name}.run.log'); shot(f'stuck-before-{name}')
            kill()
        else:
            note(f'{name} NOT TRIED'); missed += 1
            if missed == 2:  # wrong save or disc: do not go through the whole list like this
                say('two areas in a row could not be tried, stopping (right SWEEP_SAVE for this disc?)'); sys.exit(4)
            continue
        missed = 0
        old = st[2]; newlog(); l0 = load(); warp(st[0], name)
        t0 = time.time(); seen = None; ended = False
        while time.time() - t0 < secs:
            time.sleep(1)
            if not alive():
                ended = True; break
            st = state()
            if st and st[2] == name and seen is None:
                seen = time.time() - t0
            if userplays():
                kill(); say('USER IS PLAYING, stopping'); sys.exit(1)
        l1 = load(); d = max(l1[2] - l0[2], 1e-3); cores = f' cores game {(l1[1]-l0[1])/d:.1f} others {(l1[0]-l0[0]-l1[1]+l0[1])/d:.1f}' if not ended else ''
        log = newlog()
        fps = [float(x) for x in FPS.findall(log)]
        errs = [l for l in log.splitlines() if ERR.search(l)]
        under = re.findall(r'underruns (\d+)', log)
        if not ended:
            shot(name)
        st = state()
        note(f'{name} from {old} {"REACHED in %.0fs" % seen if seen is not None else "not reached"} now {st[2] if st else "no frames for 4 s"}'
             f' vblanks {" ".join("%.0f" % x for x in fps)} errors {len(errs)} underruns {under[-1] if under else "-"}{cores}'
             + (' *** PROCESS ENDED ***' if ended else '') + (' *** NO FRAMES ***' if not ended and st is None else ''))
        if fps and min(fps) < 40 and not ended:  # keep the log of a slow area
            shutil.copy(B/'run.log', pics/f'slow-{name}.run.log')
        for l in errs[:3]:
            note('   ' + l[:200]) if False else say('   ' + l[:200])
        if st is None and not ended and os.environ.get('SWEEP_KEEP'):  # leave the stuck game open to look at it
            say(f'KEPT pid {pid}'); sys.exit(3)
        if ended or st is None:
            shutil.copy(B/'run.log', pics/f'bad-{name}.run.log'); shutil.copy(B/'probe.log', pics/f'bad-{name}.probe.log')
            kill()
    shutil.copy(B/'run.log', pics/'last.run.log')
    kill()


if __name__ == '__main__':
    main()
