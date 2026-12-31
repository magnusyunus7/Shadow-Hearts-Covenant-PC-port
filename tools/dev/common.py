"""Shared parts of the developer tools: where things are, how a game is started, watched and stopped, how a log is read.

Nothing to run here. All tools find the repository from their own place and write only to out/test/.
  SHC_ROOT=<folder>      work on another checkout of the repository
  SHC_TEST_OUT=<folder>  write there and not to out/test
  SHC_STOP_IF=<a.exe,b.exe>  a test stops by itself when one of these programs runs (your other games)
"""
import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import time
from ctypes import wintypes as T
from pathlib import Path

DEV = Path(__file__).resolve().parent
ROOT = Path(os.environ.get('SHC_ROOT') or DEV.parents[1]).resolve()
OUT = ROOT / 'out'
TEST = Path(os.environ.get('SHC_TEST_OUT') or OUT / 'test').resolve()
CARD = 'BASLUS-21041-SH2'  # folder of the game on a memory card
WINDOW = DEV / 'run/window.ps1'
START_LIMIT = 90  # seconds until a started game must show a picture
if not (ROOT / 'build.py').is_file():
    sys.exit(f'STOPPED: {ROOT} is not a checkout of the repository (SHC_ROOT?)')
sys.path.insert(0, str(ROOT))
import build  # noqa: E402  (build.py of the repository)

Stop = build.Stop


def say(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def main(f):
    """Runs a tool: errors the user can do something about are one line."""
    sys.stdout.reconfigure(errors='replace')
    try:
        sys.exit(f() or 0)
    except (Stop, FileNotFoundError, PermissionError) as e:
        print(f'STOPPED: {e}', file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        print('Stopped.', file=sys.stderr)
        sys.exit(130)


def parser(doc):
    return argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)


# ---------------------------------------------------------------------------------------------------------------------
# programs

K = ctypes.WinDLL('kernel32', use_last_error=True)
U = ctypes.WinDLL('user32', use_last_error=True)
K.OpenProcess.restype = K.OpenThread.restype = K.CreateToolhelp32Snapshot.restype = T.HANDLE
K.CloseHandle.argtypes = [T.HANDLE]
K.GetThreadDescription.argtypes = [T.HANDLE, ctypes.POINTER(ctypes.c_void_p)]
K.QueryThreadCycleTime.argtypes = [T.HANDLE, ctypes.POINTER(ctypes.c_ulonglong)]
K.LocalFree.argtypes = [ctypes.c_void_p]
K.GetProcessTimes.argtypes = [T.HANDLE] + [ctypes.POINTER(ctypes.c_ulonglong)] * 4


class ThreadEntry(ctypes.Structure):
    _fields_ = [('size', T.DWORD), ('usage', T.DWORD), ('tid', T.DWORD), ('pid', T.DWORD), ('base', ctypes.c_long),
                ('delta', ctypes.c_long), ('flags', T.DWORD)]


K.Thread32First.argtypes = K.Thread32Next.argtypes = [T.HANDLE, ctypes.POINTER(ThreadEntry)]


def programs():
    """[(name, process id)] of everything that runs."""
    t = subprocess.run(['tasklist', '/fo', 'csv', '/nh'], capture_output=True, text=True, errors='replace').stdout
    return [(n, int(p)) for n, p in re.findall(r'^"([^"]+)","(\d+)"', t, re.M)]


def other_games(mine=None):
    """Running games that are not the test's own, and programs of SHC_STOP_IF."""
    stop = {n.strip().lower() for n in os.environ.get('SHC_STOP_IF', '').split(',') if n.strip()}
    return [f'{n} (process {p})' for n, p in programs()
            if p != mine and (n.lower() in stop or re.fullmatch(r'(SHC(?!-Launcher).*|ps2EntryRunner.*)\.exe', n, re.I))]


def threads(pid):
    """{thread id: (name without its number, million processor cycles so far)}"""
    out, snap, e = {}, K.CreateToolhelp32Snapshot(4, 0), ThreadEntry()
    e.size = ctypes.sizeof(e)
    ok = K.Thread32First(snap, ctypes.byref(e))
    while ok:
        if e.pid == pid:
            h = K.OpenThread(0x0840, False, e.tid)
            if h:
                text, name, cycles = ctypes.c_void_p(), '', ctypes.c_ulonglong()
                if K.GetThreadDescription(h, ctypes.byref(text)) >= 0 and text.value:
                    name = ctypes.wstring_at(text.value)
                    K.LocalFree(text)
                K.QueryThreadCycleTime(h, ctypes.byref(cycles))
                out[e.tid] = (re.sub(r'\s*#?\d+$', '', name) or '(no name)', cycles.value / 1e6)
                K.CloseHandle(h)
        ok = K.Thread32Next(snap, ctypes.byref(e))
    K.CloseHandle(snap)
    return out


def cpu(pid):
    """Seconds of processor time so far: (all programs, this program, the clock)."""
    idle, kernel, user = (ctypes.c_ulonglong() for _ in range(3))
    K.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user))
    own, h = 0, K.OpenProcess(0x1000, False, pid)
    if h:
        a, b, k, u = (ctypes.c_ulonglong() for _ in range(4))
        if K.GetProcessTimes(h, *map(ctypes.byref, (a, b, k, u))):
            own = k.value + u.value
        K.CloseHandle(h)
    return (kernel.value + user.value - idle.value) / 1e7, own / 1e7, time.time()


def window(pid):
    """The game's window, or None."""
    found = []

    @ctypes.WINFUNCTYPE(T.BOOL, T.HWND, T.LPARAM)
    def each(h, _):
        p = T.DWORD()
        U.GetWindowThreadProcessId(h, ctypes.byref(p))
        name = ctypes.create_unicode_buffer(64)
        U.GetClassNameW(h, name, 64)
        if p.value == pid and U.IsWindowVisible(h) and name.value.startswith('GLFW'):
            found.append(h)
        return True
    U.EnumWindows(each, 0)
    return found[0] if found else None


def press(pid, key):
    """Presses a function key (1 to 12) in the game's window."""
    h = window(pid)
    if not h:
        raise Stop('The game has no window.')
    scan = 0x3A + key if key <= 10 else 0x4C + key
    U.PostMessageW(T.HWND(h), 0x100, T.WPARAM(0x6F + key), T.LPARAM(scan << 16 | 1))
    time.sleep(0.15)
    U.PostMessageW(T.HWND(h), 0x101, T.WPARAM(0x6F + key), T.LPARAM(0xC0000001 | scan << 16))


def powershell(*args, wait=True):
    a = ['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(WINDOW), *map(str, args)]
    if not wait:
        return subprocess.Popen(a, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=0x08000000)
    try:
        return subprocess.run(a, stdin=subprocess.DEVNULL, capture_output=True, text=True, errors='replace', timeout=60, creationflags=0x08000000).stdout.strip()
    except subprocess.TimeoutExpired:
        return ''


# ---------------------------------------------------------------------------------------------------------------------
# discs, settings, memory card

def iso(number):
    """The path of a disc image, as given to build.py (out/state/discs.json) or in SHC_DISC1 / SHC_DISC2."""
    path = os.environ.get(f'SHC_DISC{number}')
    if not path:
        try:
            path = json.loads((build.STATE / 'discs.json').read_text()).get(str(number))
        except OSError:
            pass
    if not path or not os.path.isfile(path):
        raise Stop(f'Image of disc {number} not found. Run once: py build.py --disc{number} "<path>" --only check   (or set SHC_DISC{number})')
    return path


def disc_folder(number):
    """out/test/disc<n>: the few files of a disc the game reads as files, the same ones the launcher copies."""
    to = TEST / f'disc{number}'
    if not (to / 'ready').exists():
        disc = build.open_disc(iso(number), number)
        for name, at in disc.files.items():
            if name == 'SYSTEM.CNF' or name == build.BOOT[number][0] or name.startswith('MODULES/'):
                (to / name).parent.mkdir(parents=True, exist_ok=True)
                (to / name).write_bytes(disc.read(*at))
        (to / 'ready').touch()
    return to


def launcher_settings():
    """The settings SHC-Launcher.exe gives the game, read from its source: one place for them."""
    text = (ROOT / 'release/launcher/src/launcher.cpp').read_text(encoding='utf-8')
    table = re.search(r'fixed\[\]\[2\] = \{(.*?)\n\s*\};', text, re.S)
    found = dict(re.findall(r'\{L"(\w+)", L"([^"]*)"\}', table[1])) if table else {}
    if 'PS2X_GS_THREAD' not in found:
        raise Stop('The table of settings in release/launcher/src/launcher.cpp has another form now; please adapt launcher_settings() in tools/dev/common.py.')
    return found


def physical_cores():
    size = T.DWORD()
    K.GetLogicalProcessorInformationEx(0, None, ctypes.byref(size))
    b, n, at = ctypes.create_string_buffer(size.value), 0, 0
    if K.GetLogicalProcessorInformationEx(0, b, ctypes.byref(size)):
        while at < size.value:
            at += int.from_bytes(b.raw[at + 4:at + 8], 'little')
            n += 1
    return max(2, n or (os.cpu_count() or 4) // 2)


def pairs(items):
    """['A=1', 'B=', ''] -> {'A': '1', 'B': ''}; empty entries are left out, an empty value removes the variable."""
    out = {}
    for x in items or ():
        for one in x.split(';'):
            if one.strip():
                name, eq, value = one.strip().partition('=')
                if not eq:
                    raise Stop(f'--env {one}: NAME=value is needed.')
                out[name] = value
    return out


def make_card(folder, save):
    """A memory card for a test: the save in all four places, so that the load screen always finds it. Never your own card."""
    save = Path(save)
    if save.is_dir():
        raise Stop(f'{save} is a folder; give one save file, for example saves\\mc0\\{CARD}\\SH2-000')
    if not save.is_file() or save.stat().st_size != 12332:
        raise Stop(f'{save} is not a save of the game (a file SH2-0NN with 12332 bytes).')
    to = folder / 'card/mc0' / CARD
    shutil.rmtree(folder / 'card', ignore_errors=True)
    to.mkdir(parents=True)
    for n in (CARD, 'SH2.ICO', 'icon.sys'):
        if not (save.parent / n).is_file():
            raise Stop(f'{save.parent / n} is missing: the save must lie in the folder of its memory card.')
        shutil.copy(save.parent / n, to / n)
    for i in range(4):
        shutil.copy(save, to / f'SH2-{i:03}')
    return to


# ---------------------------------------------------------------------------------------------------------------------
# the game

LOAD = 'wait 15000\nrepeat 8 start 400 1500\ncross 400 3000\ncross 400 3000\nup 400 1000\ncross 400 15000\ncross 400 12000\n'  # title -> last save


def game_options(p, save=True):
    p.add_argument('--exe', metavar='FILE', help='game to test (default: out/link/SHC.exe)')
    p.add_argument('--env', action='append', metavar='A=1;B=2', help='more settings for the game; A= takes one away')
    p.add_argument('--sound', action='store_true', help='with sound (default: muted)')
    p.add_argument('--disc', type=int, choices=(1, 2), default=1, help='start with this disc')
    p.add_argument('--tag', help='name of the folder in out/test for this run')
    if save:
        p.add_argument('--save', metavar='FILE', help=f'save to load, for example saves\\mc0\\{CARD}\\SH2-003 (it is copied)')


class Game:
    """One test run in out/test/<tag>/: run.log, run.out, pad.txt, probe.txt, probe.log, card/."""
    def __init__(self, tag, exe=None, env=None, sound=False, disc=1, save=None, pad=''):
        self.folder = TEST / tag
        self.exe = Path(exe or OUT / 'link/SHC.exe').resolve()
        self.extra, self.sound, self.disc, self.save, self.pad = dict(env or {}), sound, disc, save, pad
        self.log, self.p, self.at = self.folder / 'run.log', None, 0
        self.fresh = True

    @property
    def pid(self):
        return self.p.pid if self.p else None

    def settings(self):
        """Everything the game gets; the player's own PS2X_ and SHC_ variables are left out, as the launcher does."""
        f = self.folder
        env = {k: v for k, v in os.environ.items() if not re.match(r'(PS2X_|SHC_)', k, re.I)}
        s = dict(PS2X_CD_IMAGE=iso(1))
        if self.disc == 2:
            s |= dict(PS2X_CD_IMAGE_2=iso(2), PS2X_CD_ROOT_2=str(disc_folder(2)), PS2X_START_DISC='2')
        s |= dict(PS2X_VULKAN_MC_ROOT=str(f / 'card/mc0'), PS2X_GSDUMP=str(f / 'capture.bin'), PS2X_GS_WORKERS=str(physical_cores()))
        s |= launcher_settings()
        s |= dict(PS2X_ERROR_BOX='0', PS2X_CARD_BACKUP='0', PS2X_PAD_SCRIPT=str(f / 'pad.txt'), PS2X_PROBE_FILE=str(f / 'probe.txt'),
                  PS2X_PROBE_LOG=str(f / 'probe.log'))
        for k, v in (s | self.extra).items():
            if v:
                env[k] = v
            else:
                env.pop(k, None)
        dlls = [self.exe.parent, build.DEPS / 'ffmpeg/bin']
        env['PATH'] = ';'.join(map(str, dlls)) + ';' + env.get('PATH', env.get('Path', ''))
        return env

    def start(self, tries=5):
        if not self.exe.is_file():
            raise Stop(f'{self.exe} does not exist. Build it first: py build.py')
        others = other_games()
        if others:
            raise Stop('Another game is running: ' + ', '.join(others))
        self.folder.mkdir(parents=True, exist_ok=True)
        if self.save:
            make_card(self.folder, self.save)
        else:
            (self.folder / 'card/mc0').mkdir(parents=True, exist_ok=True)
        (self.folder / 'pad.txt').write_text(self.pad)
        env, program = self.settings(), disc_folder(1) / build.BOOT[1][0]
        run = self.exe
        if not self.sound:  # a file name of its own: Windows remembers the volume mixer's mute for each program file
            run = TEST / 'SHC-quiet.exe'
            run.unlink(missing_ok=True)
            try:
                os.link(self.exe, run)
            except OSError:
                shutil.copy(self.exe, run)
        for n in range(1, tries + 1):
            for f in ('probe.txt', 'probe.log'):
                (self.folder / f).write_text('')
            how = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=7)  # in the background, the window you work in stays in front
            with open(self.log, 'wb') as err, open(self.folder / 'run.out', 'wb') as out:
                self.p = subprocess.Popen([str(run), str(program)], cwd=self.folder, env=env, stdin=subprocess.DEVNULL, stdout=out, stderr=err, startupinfo=how)
            self.at = 0
            if not self.sound:
                powershell('-mute', self.pid, wait=False)
            why = self.wait_start()
            if not why:
                self.t0 = time.time()
                return self
            self.kill()
            say(f'start {n} of {tries}: {why}')
        raise Stop(f'The game did not start in {tries} tries ({why}). Log: {self.log}')

    def wait_start(self):
        """'' when the game shows pictures; else what went wrong. Never waits longer than START_LIMIT."""
        t0 = time.time()
        while time.time() - t0 < START_LIMIT:
            time.sleep(0.5)
            text = self.text()
            if 'missing-target' in text:  # a race in the first seconds, seen now and then
                return 'missing-target while starting'
            if not self.alive():
                last = [l for l in text.splitlines() if l.strip()][-1:]
                return f'the program ended with code {self.p.returncode} {last}'
            self.show()
            if '[frame:rate]' in text and time.time() - t0 >= 10:
                return ''
        return f'no picture in {START_LIMIT} s'

    def show(self):
        """A minimised window is slower and draws nothing, so it is opened behind the others, without the focus."""
        h = window(self.pid)
        if h and U.IsIconic(T.HWND(h)):
            U.ShowWindow(T.HWND(h), 4)

    def alive(self):
        return self.p is not None and self.p.poll() is None

    def kill(self):
        if self.alive():
            self.p.kill()
        if self.p:
            try:
                self.p.wait(60)
            except subprocess.TimeoutExpired:
                raise Stop(f'Process {self.pid} does not end.')

    def interrupted(self):
        return other_games(self.pid)

    def text(self):
        try:
            return self.log.read_bytes().replace(b'\0', b'').decode('latin1')
        except OSError:
            return ''

    def new_text(self):
        """What came to the log since the last call."""
        with open(self.log, 'rb') as f:
            f.seek(self.at)
            d = f.read()
            self.at = f.tell()
        return d.replace(b'\0', b'').decode('latin1')

    def probe(self, text):
        (self.folder / 'probe.txt').write_text(text)

    def shot(self, name):
        self.show()
        return powershell('-shot', self.pid, '-out', self.folder / f'{name}.png')

    def memory(self):
        t = subprocess.run(['tasklist', '/fi', f'pid eq {self.pid}', '/fo', 'csv', '/nh'], capture_output=True, text=True, errors='replace').stdout
        m = re.search(r'"([\d.,\s]+) K"', t)
        return int(re.sub(r'\D', '', m[1])) // 1024 if m else 0


# ---------------------------------------------------------------------------------------------------------------------
# logs

BAD = re.compile(r'backend call failed|missing-target|abort|exception|draw failed|access violation|unimplemented|device lost|CHECK:|\[fatal\]|\bmismatch\b', re.I)
MISMATCHES = re.compile(r'\b0*[1-9]\d* mismatches')  # the self-checks report "0 mismatches" when all is well


def bad_lines(text):
    return [l for l in text.splitlines() if BAD.search(l) or MISMATCHES.search(l)]


def rates(text):
    """[(pictures/s, vblanks/s)] of the [frame:rate] lines, one every 5 s; 60 vblanks/s = full speed."""
    return [(float(a), float(b)) for a, b in re.findall(r'uploads_per_s=([\d.]+) guest_vblank_per_s=([\d.]+)', text)]


def underruns(text):
    n = re.findall(r'underruns (\d+)', text)
    return int(n[-1]) if n else 0


def standstill(text):
    """(longest, at the end) time without a new picture in seconds; the game's sound and clock can go on in a freeze."""
    longest = now = 0
    for n in re.findall(r'^\[flip:src\] flips (\d+)', text, re.M):
        now = now + 10 if n == '0' else 0
        longest = max(longest, now)
    return longest, now


def summary(text, seconds=None):
    v = [b for _, b in rates(text)]
    if not v:
        return 'no [frame:rate] line in the log'
    long, end = standstill(text)
    s = (f'vblanks/s mean {sum(v) / len(v):.1f} min {min(v):.1f} | errors {len(bad_lines(text))} | underruns {underruns(text)} | '
         f'standstill longest {long} s, at the end {end} s' + ('  <== FROZEN' if end >= 20 else ''))
    if seconds and len(v) < seconds / 5 * 0.9:
        s += f' | only {len(v)} of {seconds // 5} speed lines: the window was minimised or the PC slept, do not count this run'
    return s


# ---------------------------------------------------------------------------------------------------------------------
# tests written in C++

def options(vs=None):
    return argparse.Namespace(vs=vs, profile=None, dry_run=False, discs={})


def compiler(args, what, o=None):
    """cl, link or lib from the folder of the repository (paths as in build.py). SHC_COMPILE_LOCK=<folder>: one compiler at a time for several people."""
    o = o or options()
    lock = os.environ.get('SHC_COMPILE_LOCK')
    if lock:
        t = time.time()
        while True:
            try:
                os.mkdir(lock)
                break
            except FileExistsError:
                if time.time() - t > 540:
                    raise Stop(f'{lock} is still taken after 9 minutes.')
                time.sleep(5)
    try:
        TEST.mkdir(parents=True, exist_ok=True)
        rsp = TEST / 'compiler.rsp'
        rsp.write_text('\n'.join(f'"{a}"' if ' ' in str(a) and '"' not in str(a) else str(a) for a in args[1:]))
        build.run([build.tool(o, args[0]), '@' + str(rsp)], what, env=build.vc_env(o), log=TEST / 'compiler.log')
    finally:
        if lock:
            os.rmdir(lock)
