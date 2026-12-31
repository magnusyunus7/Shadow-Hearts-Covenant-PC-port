#!/usr/bin/env python3
"""Builds the PC port of Shadow Hearts: Covenant from your own two discs (USA, SLUS-21041).

    py build.py --disc1 "D:\\disc 1.iso" --disc2 "D:\\disc 2.iso"

The finished game is in out\\SHC-<version>. Everything the build makes is in the folder "out". Start the same command again
after a stop: finished steps and files are skipped."""
import argparse, ctypes, hashlib, json, os, re, shutil, subprocess, sys, time, zipfile
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent
OUT = ROOT / 'out'
DEPS, DISC, GEN, OBJ, LINK, STATE = (OUT / n for n in ('deps', 'disc', 'gen', 'obj', 'link', 'state'))
STEPS = ('check', 'deps', 'disc', 'gen', 'compile', 'link', 'package')
ABOUT = {'check': 'a few seconds', 'deps': 'downloads and builds the recompiler, 5 to 10 minutes, 350 MB', 'disc': 'a few seconds, 15 MB',
         'gen': 'about 5 minutes, 350 MB', 'compile': 'the long one: 3 to 4 hours with 8 GB of memory, less with more; 700 MB', 'link': 'about 2 minutes, 400 MB',
         'package': 'less than a minute, 320 MB'}
DISK_GB = 4

# Everything from the net: the commit of a git repository or the SHA-256 of a file decides, not the name.
GIT = {
    'ps2recomp': ('https://github.com/ran-j/PS2Recomp.git', 'e5636981a1c9de368f6b71e819c3dc188dfedbf4'),
    'raylib': ('https://github.com/raysan5/raylib.git', 'c1ab645ca298a2801097931d1079b10ff7eb9df8'),        # 5.5
    'imgui': ('https://github.com/ocornut/imgui.git', 'b1bcb12a624af7509894c8e77dd47416997777fa'),          # v1.92.7-docking
    'rlimgui': ('https://github.com/raylib-extras/rlImGui.git', '118221c8a532501a3c2c236b62950877cbefc2b4'),  # Raylib_5_5
    # used by the recompiler
    'elfio': ('https://github.com/serge1/ELFIO.git', '8ae6cec5d60495822ecd57d736f66149da9b1830'),
    'toml11': ('https://github.com/ToruNiina/toml11.git', 'be08ba2be2a964edcdb3d3e3ea8d100abc26f286'),
    'fmt': ('https://github.com/fmtlib/fmt.git', '407c905e45ad75fc29bf0f9bb7c5c2fd3475976f'),
    'libdwarf': ('https://github.com/davea42/libdwarf-code.git', '2e088b983562860f497b4fd789a3e61524eb857c'),
    'rabbitizer': ('https://github.com/Decompollaborate/rabbitizer.git', 'd5804fa488474830a47fbf9f3693048ec1e45589'),
}
FFMPEG = ('ffmpeg-n7.1-241205-lgpl-amd64-shared.zip',
          'https://github.com/System233/ffmpeg-msvc-prebuilt/releases/download/n7.1-241205/ffmpeg-n7.1-241205-lgpl-amd64-shared.zip',
          'b985887dbca8c0a9a4c47f9d2bac7ec3ab994335b1b7fe7000bdb1dcd772ac68')
DLLS = ('avcodec-61 avutil-59 swresample-5 swscale-8 brotlicommon brotlidec brotlienc jxl jxl_cms jxl_threads libsharpyuv '
        'libwebp libwebpmux zlib1').split()
PLACES = {'gen': 'out/gen', 'raylib': 'out/deps/raylib', 'imgui': 'out/deps/imgui', 'rlimgui': 'out/deps/rlimgui',
          'ffmpeg': 'out/deps/ffmpeg'}


class Stop(Exception):
    """An error the user can do something about: one clear message, no Python trace."""
    code = 1


class Later(Stop):
    """--minutes: the time is over, but not everything is compiled."""
    code = 3


def say(*a):
    print(*a, flush=True)


def run(args, what, cwd=ROOT, env=None, show=False, log=None):
    """Runs a program; on an error the last lines and the place of the whole log are shown."""
    log = log or STATE / 'last.log'
    log.parent.mkdir(parents=True, exist_ok=True)
    with open(log, 'w', encoding='utf-8', errors='replace') as f:
        p = subprocess.Popen([str(a) for a in args], cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace')
        try:
            tail = []
            for line in p.stdout:
                f.write(line)
                tail = (tail + [line.rstrip()])[-25:]
                if show:
                    say('   ', line.rstrip())
            p.wait()
        except BaseException:
            p.kill()
            raise
    if p.returncode:
        raise Stop(f'{what} failed (exit code {p.returncode}).\n' + ('' if show else '\n'.join('    ' + t for t in tail) + '\n') +
                   f'The whole log: {log}')


def sha(path, name='sha256'):
    h = hashlib.new(name)
    with open(path, 'rb') as f:
        while b := f.read(1 << 20):
            h.update(b)
    return h.hexdigest()


_hashes = {}


def filehash(path):
    """SHA-256 of a source file, read once per run. '' = not there."""
    path = str(path)
    if path not in _hashes:
        _hashes[path] = sha(path) if os.path.isfile(path) else ''
    return _hashes[path]


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


def tree(folder, pattern='*'):
    return {p.relative_to(ROOT).as_posix(): filehash(p) for p in sorted(folder.rglob(pattern))
            if p.is_file() and '__pycache__' not in p.parts}


def done(step, key=None):
    """With a key: is this step finished for exactly these inputs? done(step, None) forgets it."""
    f = STATE / f'{step}.json'
    if key is None:
        f.unlink(missing_ok=True)
        return False
    return f.exists() and json.loads(f.read_text()).get('key') == key


def finish(step, key):
    STATE.mkdir(parents=True, exist_ok=True)
    (STATE / f'{step}.json').write_text(json.dumps({'key': key}))


# ---------------------------------------------------------------------------------------------------------------------
# Windows: memory and job objects (peak memory of a compiler, and nothing is left running after Ctrl+C)

class MemoryStatus(ctypes.Structure):
    _fields_ = [('size', wintypes.DWORD), ('load', wintypes.DWORD)] + [(n, ctypes.c_uint64) for n in (
        'total', 'free', 'totalCommit', 'freeCommit', 'totalVirtual', 'freeVirtual', 'extended')]


def memory():
    m = MemoryStatus()
    m.size = ctypes.sizeof(m)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m


class JobLimits(ctypes.Structure):
    _fields_ = [('processTime', ctypes.c_int64), ('jobTime', ctypes.c_int64), ('flags', wintypes.DWORD),
                ('minSet', ctypes.c_size_t), ('maxSet', ctypes.c_size_t), ('processes', wintypes.DWORD),
                ('affinity', ctypes.c_size_t), ('priority', wintypes.DWORD), ('scheduling', wintypes.DWORD),
                ('io', ctypes.c_uint64 * 6), ('processMemory', ctypes.c_size_t), ('jobMemory', ctypes.c_size_t),
                ('peakProcess', ctypes.c_size_t), ('peakJob', ctypes.c_size_t)]


class Job:
    """A program in a job object of its own."""
    def __init__(self, args, log, env):
        k = ctypes.windll.kernel32
        k.CreateJobObjectW.restype = wintypes.HANDLE
        self.job = wintypes.HANDLE(k.CreateJobObjectW(None, None))
        limits = JobLimits()
        limits.flags = 0x2000  # kill on close
        k.SetInformationJobObject(self.job, 9, ctypes.byref(limits), ctypes.sizeof(limits))
        self.log = open(log, 'wb')
        self.start = time.time()
        self.p = subprocess.Popen([str(a) for a in args], cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=self.log,
                                  stderr=subprocess.STDOUT, creationflags=0x4000)  # below normal priority
        k.AssignProcessToJobObject(self.job, wintypes.HANDLE(int(self.p._handle)))

    def peak(self):
        limits = JobLimits()
        ctypes.windll.kernel32.QueryInformationJobObject(self.job, 9, ctypes.byref(limits), ctypes.sizeof(limits), None)
        return limits.peakJob

    def poll(self):
        return self.p.poll()

    def close(self):
        ctypes.windll.kernel32.CloseHandle(self.job)
        self.p.wait()
        self.log.close()


# ---------------------------------------------------------------------------------------------------------------------
# check

def program(name, *more):
    found = shutil.which(name)
    if found:
        return Path(found)
    return next((Path(m) for m in more if m and Path(m).is_file()), None)


def visual_studio(wanted=None):
    """Folder of Visual Studio 2022 with the C++ compiler, or None."""
    if wanted:
        return Path(wanted)
    vswhere = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    if not vswhere.exists():
        return None
    r = subprocess.run([str(vswhere), '-products', '*', '-version', '[17.0,18.0)', '-requires',
                        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-latest', '-property', 'installationPath', '-utf8'],
                       capture_output=True, text=True, encoding='utf-8')
    lines = r.stdout.strip().splitlines()
    return Path(lines[0]) if lines else None


_env = None


def vc_env(o):
    """The environment of the "x64 Native Tools" prompt."""
    global _env
    if _env is None:
        vs = visual_studio(o.vs)
        bat = vs and vs / 'VC/Auxiliary/Build/vcvars64.bat'
        if not bat or not bat.exists():
            raise Stop('Visual Studio 2022 with C++ is missing. Run: py build.py --only check')
        r = subprocess.run(f'cmd /d /s /c ""{bat}" >nul 2>nul && set"', capture_output=True, text=True, errors='replace')
        env = dict(l.split('=', 1) for l in r.stdout.splitlines() if '=' in l and not l.startswith('='))
        if 'INCLUDE' not in env and 'Include' not in env:
            raise Stop(f'{bat} did not set up the compiler. Repair Visual Studio with its installer.')
        env['VSLANG'] = '1033'   # English messages
        env['PYTHONHASHSEED'] = '0'  # the same output of the translators every time
        env['PYTHONUTF8'] = '1'
        env.pop('CL', None)
        env.pop('_CL_', None)
        _env = env
    return _env


def tool(o, name):
    path = shutil.which(name, path=vc_env(o).get('Path') or vc_env(o).get('PATH'))
    if not path:
        raise Stop(f'{name}.exe is missing in Visual Studio. Install "Desktop development with C++" with the Visual Studio Installer.')
    return path


def cmake_path(o):
    vs = visual_studio(o.vs)
    return program('cmake', r'C:\Program Files\CMake\bin\cmake.exe',
                   vs and vs / 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe')


def git_path():
    return program('git', r'C:\Program Files\Git\cmd\git.exe')


def step_check(o):
    bad = []

    def line(ok, name, text, fix=''):
        say(f'  {"ok     " if ok else "MISSING" if fix else "note   "} {name}: {text}')
        if not ok and fix:
            bad.append((name, fix))

    v = sys.getwindowsversion()
    line(v.build >= 15063 and sys.maxsize > 2**32, 'Windows and Python', f'Windows build {v.build}, Python {sys.version.split()[0]}',
         'Windows 10 (1703) or 11 and the 64-bit Python are needed.  winget install -e --id Python.Python.3.13')
    vs = visual_studio(o.vs)
    text = 'not found'
    if vs:
        version = (vs / 'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt')
        version = version.read_text().strip() if version.exists() else '?'
        text = f'compiler {version} in {vs}' + ('' if version.startswith('14.44') else ' (made and tested with 14.44)')
    line(bool(vs), 'Visual Studio 2022 with C++', text,
         'winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add '
         'Microsoft.VisualStudio.Workload.VCTools --includeRecommended"   (about 7 GB)')
    if vs:
        try:
            kit = all(tool(o, t) for t in ('cl', 'link', 'lib', 'rc'))
            line(kit, 'Windows SDK', vc_env(o).get('WindowsSDKVersion', '?').strip('\\'))
        except Stop as e:
            line(False, 'Windows SDK', 'not found', str(e))
    cm, gi = cmake_path(o), git_path()
    line(bool(cm), 'CMake', str(cm or 'not found'), 'winget install -e --id Kitware.CMake')
    line(bool(gi), 'Git', str(gi or 'not found'), 'winget install -e --id Git.Git')
    m = memory()
    line(m.total > 7 << 30, 'Memory', f'{m.total / 2**30:.1f} GB, {m.free / 2**30:.1f} GB free now' +
         ('' if m.total > 7 << 30 else ' (8 GB are recommended)') + ('' if m.free > 3 << 30 else '; close other programs, the biggest files need up to 3.5 GB'))
    free = shutil.disk_usage(ROOT).free
    line(free > DISK_GB << 30, 'Disk', f'{free / 2**30:.0f} GB free, the build needs about {DISK_GB} GB', f'Make {DISK_GB} GB free on {ROOT.drive}')
    line(len(str(ROOT)) <= 120, 'Folder', str(ROOT), 'Move the folder to a shorter path, for example C:\\SHC-build')
    if not ctypes.windll.kernel32.IsProcessorFeaturePresent(40):
        line(False, 'Processor', 'no AVX2: the game can be built, but does not run here')
    for n in (1, 2):
        image = o.discs.get(n)
        if image:
            open_disc(image, n)
            line(True, f'Disc {n}', image)
        else:
            line(n == 2, f'Disc {n}', 'not given' + (' (needed for playing, not for the build)' if n == 2 else ''), f'--disc{n} "<path of your ISO image>"')
    if o.gen_from:
        bad = [b for b in bad if b[0] != 'Disc 1']
    if bad:
        raise Stop('Something is missing:\n' + '\n'.join(f'  {n}\n      {f}' for n, f in bad) + '\nThen open a new PowerShell window and start the build again.')


# ---------------------------------------------------------------------------------------------------------------------
# deps

def git_dep(o, name, url, commit):
    d, git = DEPS / name, git_path()
    if not git:
        raise Stop('Git is missing.  winget install -e --id Git.Git')
    base = [git, '-c', 'core.autocrlf=false', '-c', 'core.longpaths=true', '-c', 'advice.detachedHead=false']
    head = lambda: subprocess.run([str(x) for x in base] + ['rev-parse', 'HEAD'], cwd=d, capture_output=True, text=True).stdout.strip()
    if (d / '.git').exists() and head() == commit and (d / '.complete').exists():
        return False
    say(f'  {name} {commit[:10]}')
    d.mkdir(parents=True, exist_ok=True)
    if not (d / '.git').exists():
        run(base + ['init', '-q'], f'git init for {name}', cwd=d)
    local = o.deps_from and Path(o.deps_from) / name
    for attempt in range(1 if local and local.exists() else 3):
        try:
            run(base + ['fetch', '-q', '--depth', '1', local if local and local.exists() else url, commit], f'The download of {url}', cwd=d)
            break
        except Stop:
            if attempt == 2 or local:
                raise
            time.sleep(5)
    run(base + ['checkout', '-q', '--force', commit], f'Unpacking {name}', cwd=d)
    if head() != commit:
        raise Stop(f'{name}: not the expected commit {commit}')
    (d / '.complete').write_text('')
    return True


def ffmpeg(o):
    name, url, want = FFMPEG
    d, z = DEPS / 'ffmpeg', DEPS / name
    if (d / '.complete').exists() and (d / '.complete').read_text() == want:
        return
    if not z.exists() or sha(z) != want:
        local = o.deps_from and Path(o.deps_from) / name
        part = z.with_suffix('.part')
        if local and local.exists():
            shutil.copyfile(local, part)
        else:
            import urllib.request
            say('  FFmpeg (35 MB)')
            for attempt in range(3):
                try:
                    with urllib.request.urlopen(url, timeout=60) as r, open(part, 'wb') as f:
                        shutil.copyfileobj(r, f, 1 << 20)
                    break
                except OSError as e:
                    if attempt == 2:
                        raise Stop(f'The download of {url} failed: {e}')
                    time.sleep(5)
        if sha(part) != want:
            part.unlink()
            raise Stop(f'{name} is not the expected file (SHA-256 differs). Start the build again; if it stays so, open an issue.')
        part.replace(z)
    shutil.rmtree(d, ignore_errors=True)
    with zipfile.ZipFile(z) as f:
        for i in f.infolist():
            m = re.search(r'(?:^|/)((?:include|bin|licenses)/.+)$', i.filename)
            if m and not i.is_dir() and '..' not in m[1]:
                to = d / m[1]
                to.parent.mkdir(parents=True, exist_ok=True)
                to.write_bytes(f.read(i))
    missing = [n for n in DLLS if not (d / 'bin' / f'{n}.dll').exists()]
    if missing:
        raise Stop(f'{name}: missing {", ".join(missing)}')
    (d / '.complete').write_text(want)


def recomp_patch():
    found = sorted((ROOT / 'patches').glob('ps2recomp-e563698*.patch'))
    if len(found) != 1:
        raise Stop(f'patches/: one patch ps2recomp-e563698*.patch expected, {len(found)} found')
    return found[0]


RECOMP = DEPS / 'recomp-build/ps2xRecomp/Release/ps2_recomp.exe'


def step_deps(o):
    DEPS.mkdir(parents=True, exist_ok=True)
    for name, (url, commit) in GIT.items():
        if name == 'ps2recomp' and o.gen_from or o.gen_from and name in ('elfio', 'toml11', 'fmt', 'libdwarf', 'rabbitizer'):
            continue
        if name != 'ps2recomp':
            git_dep(o, name, url, commit)
    ffmpeg(o)
    if o.gen_from:
        return
    patch = recomp_patch()
    key = digest([GIT, sha(patch), str(visual_studio(o.vs))])
    if done('recomp', key) and RECOMP.exists():
        return
    (DEPS / 'ps2recomp' / '.complete').unlink(missing_ok=True)
    git_dep(o, 'ps2recomp', *GIT['ps2recomp'])
    git, src = git_path(), DEPS / 'ps2recomp'
    run([git, '-c', 'core.autocrlf=false', 'clean', '-fdq'], 'git clean', cwd=src)
    run([git, '-c', 'core.autocrlf=false', 'apply', '--whitespace=nowarn', patch], f'{patch.name}', cwd=src)
    say('  building the recompiler (a few minutes)')
    build = DEPS / 'recomp-build'
    shutil.rmtree(build, ignore_errors=True)
    cm = cmake_path(o)
    if not cm:
        raise Stop('CMake is missing.  winget install -e --id Kitware.CMake')
    off = [f'-DPS2X_BUILD_{x}=OFF' for x in ('RUNTIME', 'ANALYZER', 'TEST', 'STUDIO')]
    have = [f'-DFETCHCONTENT_SOURCE_DIR_{n.upper()}={(DEPS / n).as_posix()}' for n in ('elfio', 'toml11', 'fmt', 'libdwarf', 'rabbitizer')]
    run([cm, '-S', src, '-B', build, '-G', 'Visual Studio 17 2022', '-A', 'x64', f'-DCMAKE_GENERATOR_INSTANCE={visual_studio(o.vs).as_posix()}',
         *off, *have], 'CMake for the recompiler', log=STATE / 'recomp-cmake.log')
    run([cm, '--build', build, '--config', 'Release', '--target', 'ps2_recomp', '--', '/m:1', '/v:m', '/nologo'],
        'Building the recompiler', log=STATE / 'recomp-build.log')
    if not RECOMP.exists():
        raise Stop(f'{RECOMP} was not made. Log: {STATE / "recomp-build.log"}')
    finish('recomp', key)


# ---------------------------------------------------------------------------------------------------------------------
# disc (ISO 9660, 2048 bytes per sector)

BOOT = {1: ('SLUS_210.41', 2306114928), 2: ('SLUS_210.44', 2835891584)}  # program, size of LSD.PKB


class Iso:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.size = os.path.getsize(path)
        self.files = {}
        head = self.read(16, 2048) if self.size > 1 << 20 else b''
        if head[1:6] != b'CD001':
            raise Stop(f'{path}: this is not an ISO image with 2048 bytes per sector. Make an ISO (.iso) from your disc, or convert the image.')
        self.folder(int.from_bytes(head[158:162], 'little'), int.from_bytes(head[166:170], 'little'), '', 0)

    def read(self, sector, size):
        self.f.seek(sector * 2048)
        b = self.f.read(size)
        if len(b) != size:
            raise Stop('The disc image is not complete. Please make it again from your disc.')
        return b

    def folder(self, sector, size, prefix, depth):
        if depth > 8 or not 0 < size <= 1 << 20:
            raise Stop('The disc image is damaged. Please make it again from your disc.')
        data, at = self.read(sector, size), 0
        while at < size:
            n = data[at]
            if n == 0:  # records do not cross sectors
                at = (at // 2048 + 1) * 2048
                continue
            r = data[at:at + n]
            name = r[33:33 + r[32]]
            where, length = int.from_bytes(r[2:6], 'little'), int.from_bytes(r[10:14], 'little')
            if name not in (b'\0', b'\1'):
                name = prefix + name.split(b';')[0].decode('ascii', 'replace').rstrip('.')
                if r[25] & 2:
                    self.folder(where, length, name + '/', depth + 1)
                else:
                    if where * 2048 + length > self.size:
                        raise Stop('The disc image is not complete. Please make it again from your disc.')
                    self.files[name] = (where, length)
            at += n


def open_disc(path, number):
    if not os.path.isfile(path):
        raise Stop(f'--disc{number}: {path} does not exist')
    iso = Iso(path)
    cnf = iso.files.get('SYSTEM.CNF')
    m = cnf and re.search(rb'BOOT2\s*=\s*\S*?([A-Z]{4}_\d{3}\.\d{2})', iso.read(*cnf))
    boot = m[1].decode() if m else None
    lsd = iso.files.get('LSD.PKB', (0, 0))[1]
    which = next((n for n, v in BOOT.items() if v == (boot, lsd)), None)
    if which is None:
        raise Stop(f'{path}: this is not a disc of Shadow Hearts: Covenant, USA version ({boot or "no PS2 game found"}). Only the USA version (SLUS-21041) works.')
    if which != number:
        raise Stop(f'{path} is disc {which}, but was given as --disc{number}.')
    return iso


def step_disc(o):
    want = json.loads((ROOT / 'config/disc1.json').read_text())
    here = lambda n, v: (DISC / n).is_file() and (DISC / n).stat().st_size == v[0]
    if done('disc', digest(want)) and all(here(n, v) for n, v in want.items()):
        return 'skipped'
    if 1 not in o.discs:
        raise Stop('--disc1 "<path of your ISO image of disc 1>" is needed.')
    iso = open_disc(o.discs[1], 1)
    for name, (size, hash_) in want.items():
        at = iso.files.get(name)
        data = iso.read(*at) if at else b''
        if len(data) != size or hashlib.sha256(data).hexdigest() != hash_:
            raise Stop(f'{name} on disc 1 is not as expected. The image is damaged or changed; please make it again from your disc.')
        to = DISC / name
        to.parent.mkdir(parents=True, exist_ok=True)
        to.write_bytes(data)
    finish('disc', digest(want))
    say(f'  {len(want)} files, all as expected')


# ---------------------------------------------------------------------------------------------------------------------
# gen

def generators():
    """name -> (arguments, things the result depends on)"""
    py, d, t = sys.executable, DISC, ROOT / 'tools'
    disc = json.loads((ROOT / 'config/disc1.json').read_text())
    return {
        'game': ([py, t / 'recomp/make_game.py', '--recomp', RECOMP, '--disc', d, '--config', ROOT / 'config', '--out', GEN / 'game'],
                 [disc, tree(t / 'recomp'), tree(ROOT / 'config'), filehash(RECOMP)]),
        'vu1': ([py, t / 'vu1/make_vu1.py', '--elf', d / 'SLUS_210.41', '--out', GEN / 'vu1'], [disc, tree(t / 'vu1')]),
        'iop': ([py, t / 'iop/make_iop.py', '--modules', d / 'MODULES', '--out', GEN / 'iop'], [disc, tree(t / 'iop')]),
    }


RESULT = {'game': 'units.json', 'vu1': 'vu1_programs.cpp', 'iop': 'iop_programs.cpp'}


def step_gen(o):
    if o.gen_from:
        source = Path(o.gen_from).resolve()
        for n in ('game', 'vu1', 'iop'):
            if not (source / n).is_dir():
                raise Stop(f'--gen-from: {source / n} does not exist')
            say(f'  {n}: taken from {source / n}')
            shutil.copytree(source / n, GEN / n, dirs_exist_ok=True, copy_function=copy_if_new)
            done('gen-' + n)
        return
    todo = {n: v for n, v in generators().items() if not (done('gen-' + n, digest(v[1])) and (GEN / n / RESULT[n]).exists())}
    if not todo:
        return 'skipped'
    for n, (args, inputs) in todo.items():
        if not args[1].exists():
            raise Stop(f'{args[1]} is missing')
        say(f'  {n}')
        t = time.time()
        if n != 'game':  # make_game.py cleans its folder itself
            shutil.rmtree(GEN / n, ignore_errors=True)
        (GEN / n).mkdir(parents=True, exist_ok=True)
        run(args, f'Translating ({n})', env=vc_env(o), show=True, log=STATE / f'gen-{n}.log')
        if not (GEN / n / RESULT[n]).exists():
            raise Stop(f'{args[1].name} did not write {GEN / n / RESULT[n]}')
        finish('gen-' + n, digest(inputs))
        say(f'  {n}: {sum(1 for _ in (GEN / n).glob("*.cpp"))} files in {time.time() - t:.0f} s')


def copy_if_new(a, b):
    a, b = Path(a), Path(b)
    s = a.stat()
    if not (b.exists() and b.stat().st_size == s.st_size and b.stat().st_mtime_ns == s.st_mtime_ns):
        shutil.copy2(a, b)


# ---------------------------------------------------------------------------------------------------------------------
# compile

# kind: memory in MB = a + b * MB of source, seconds = c + d * MB of source
COST = {'inline': (170, 3500, 1, 55), 'nolog': (1500, 200, 12, 22), 'plain': (500, 900, 5, 30), 'big': (400, 80, 20, 85), 'hot': (200, 450, 5, 22)}
OTHER_COST = (350, 900, 5, 40)
KINDS = ('inline', 'nolog', 'plain', 'big', 'hot', 'runtime')
PCH_KINDS = ('inline', 'nolog', 'plain')


LONG = 400  # seconds


class Unit:
    """One object file: where it comes from, how it is compiled."""
    def __init__(self, name, sources, flags, kind='', pch=''):
        self.name, self.sources, self.flags, self.kind, self.pch = name, sources, flags, kind, pch
        self.obj = f'out/{OBJ.name}/{name}.obj'
        self.compile = sources[0] if len(sources) == 1 else f'out/{OBJ.name}/{name}.cpp'
        self.alone = False

    def command(self, base):
        """Compiler and options; the same for builds with different --name."""
        return digest([base, [f.replace(f'out/{OBJ.name}/', 'out/obj/') for f in self.flags], self.sources])

    def cost(self):
        mb = sum(os.path.getsize(ROOT / s) if (ROOT / s).exists() else 0 for s in self.sources) / 1e6
        a, b, c, d = COST.get(self.kind, OTHER_COST)
        if self.kind == 'big' and 'register_functions' not in self.name:
            d *= max(mb, 1)  # one function per file: the time grows with the square of its size
        return min(a + b * mb, 2900), c + d * mb  # files need up to 3500 MB


def set_name(name):
    """--name: objects and the program of a second build have folders of their own; what is equal is shared with the first."""
    global OBJ, LINK, EXE
    OBJ, LINK = OUT / f'obj-{name}', OUT / f'link-{name}'
    EXE = LINK / 'SHC.exe'
    if not OBJ.exists() and (OUT / 'obj').exists():
        shutil.copytree(OUT / 'obj', OBJ, copy_function=os.link)


def load_plan(cl_more=()):
    """All units and the list for the linker, from src/sources.json and out/gen/game/units.json."""
    conf = json.loads((ROOT / 'src/sources.json').read_text())
    fill = lambda s: s.format(**PLACES) if s.startswith('{') else 'src/' + s
    units, link, libs = [], [], {}
    flags = {}
    for n, f in conf['flags'].items():
        flags[n] = f['cl'].split() + list(cl_more) + ['/I' + (i.format(**PLACES) if '{' in i else i) for i in f['include']]
    short = lambda s: re.sub(r'^(src/ps2xRuntime/src|src/ps2xIOP/src|out/deps)/|\.\w+$', '', s)

    def add(name, sources, group, kind='', pch=''):
        fl = flags[group]
        if pch:
            fl = [f'/{pch}pch.h', f'/Fpout/{OBJ.name}/game.pch', '/FIpch.h'] + fl
        units.append(Unit(name, sources, fl, kind, pch))
        return units[-1]

    index = GEN / 'game/units.json'
    if not index.exists():
        raise Stop('The game code is not translated yet (out/gen/game/units.json is missing). Run the step gen first.')
    game = json.loads(index.read_text(encoding='utf-8'))
    if game.get('version') != 1:
        raise Stop('units.json: unknown version')
    names = set()
    for u in game['units']:
        if u['kind'] not in KINDS or not u['files'] or u['name'] in names:
            raise Stop(f'units.json: bad entry {u["name"]}')
        names.add(u['name'])
    taken = set()

    for e in conf['link']:
        if 'file' in e:
            link.append(add(short('src/' + e['file']), ['src/' + e['file']], e['flags']).obj)
        elif 'pch' in e:
            link.append(add('pch', ['src/ps2xRuntime/src/runner_support/pch.cpp'], 'pch', pch='Yc').obj)
        elif 'lib' in e:
            link.append(f'out/{LINK.name}/{e["lib"]}.lib')
        elif 'ffmpeg' in e:
            link.append(f'{PLACES["ffmpeg"]}/bin/{e["ffmpeg"]}.lib')
        elif 'system' in e:
            link.append(e['system'] + '.lib')
        elif e['generated'] == 'game':
            for u in game['units']:
                if u['name'] in taken or e['kind'] not in ('*', u['kind']):
                    continue
                taken.add(u['name'])
                group = 'gameruntime' if u['kind'] == 'runtime' else u['kind']
                files = [f'out/gen/game/{f}' for f in u['files']]
                link.append(add('game/' + u['name'], files, group, u['kind'], 'Yu' if u['kind'] in PCH_KINDS else '').obj)
        else:
            found = sorted((GEN / e['generated']).glob('*.cpp'))
            if not found:
                raise Stop(f'out/gen/{e["generated"]} has no .cpp file. Run the step gen first.')
            for f in found:
                link.append(add(f'{e["generated"]}/{f.stem}', [f.relative_to(ROOT).as_posix()], e['flags']).obj)
    for n, l in conf['libs'].items():
        if 'def' in l:
            libs[n] = 'src/' + l['def']
            continue
        libs[n] = []
        for part in (l, l.get('extra')):
            for f in part['files'] if part else ():
                libs[n].append(add(short(fill(f)), [fill(f)], part['flags']).obj)
    twice = [k for k in {u.obj.lower() for u in units} if sum(u.obj.lower() == k for u in units) > 1] if len({u.obj.lower() for u in units}) != len(units) else []
    if twice:
        raise Stop(f'Two units have the same name: {twice[:5]}')
    return units, link, libs


def compiler_id(o):
    r = subprocess.run([tool(o, 'cl')], env=vc_env(o), capture_output=True, text=True, errors='replace')
    return re.search(r'\d+\.\d+\.\d+(\.\d+)?', r.stderr)[0] + ' ' + vc_env(o).get('WindowsSDKVersion', '')


def unit_state(u):
    f = ROOT / (u.obj[:-4] + '.json')
    try:
        return json.loads(f.read_text())
    except (OSError, ValueError):
        return {}


def up_to_date(u, base):
    s = unit_state(u)
    return (s.get('command') == u.command(base) and (ROOT / u.obj).exists() and
            all(filehash(ROOT / f) == h for f, h in s['files'].items() if not f.startswith('out/obj')))


def write_if_new(path, text):
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.unlink(missing_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')


def start_unit(o, u):
    obj = ROOT / u.obj
    obj.parent.mkdir(parents=True, exist_ok=True)
    obj.unlink(missing_ok=True)  # not written over: builds with --name share unchanged files
    if u.pch == 'Yc':
        obj.with_name('game.pch').unlink(missing_ok=True)
    if len(u.sources) > 1:
        write_if_new(ROOT / u.compile, ''.join(f'#include "{Path(s).name}"\n' for s in u.sources))
        _hashes.pop(str(ROOT / u.compile), None)
    quote = lambda a: f'"{a}"' if ' ' in a else a
    rsp = obj.with_suffix('.rsp')
    rsp.write_text(' '.join(map(quote, [*u.flags, '/c', '/Fo' + u.obj, '/sourceDependencies', u.obj[:-4] + '.deps', u.compile])))
    return Job([tool(o, 'cl'), '@' + rsp.relative_to(ROOT).as_posix()], obj.with_suffix('.log'), vc_env(o))


def finish_unit(u, base, seconds, peak):
    deps = json.loads((ROOT / (u.obj[:-4] + '.deps')).read_text(encoding='utf-8'))['Data']
    files = {f: filehash(ROOT / f) for f in [*u.sources, u.compile]}
    root = str(ROOT).lower() + '\\'
    for f in deps['Includes']:
        if f.lower().startswith(root):
            f = f[len(root):].replace('\\', '/')
            files[f] = filehash(ROOT / f)
    if u.pch == 'Yu':
        files.update(unit_state(Unit('pch', ['-'], []))['files'])
    state = ROOT / (u.obj[:-4] + '.json')
    state.unlink(missing_ok=True)
    state.write_text(json.dumps(dict(command=u.command(base), files=files, seconds=round(seconds, 1), peak=peak >> 20)))
    for x in ('.deps', '.rsp', '.log'):
        (ROOT / (u.obj[:-4] + x)).unlink(missing_ok=True)


def errors(log):
    text = log.read_text(encoding='utf-8', errors='replace') if log.exists() else ''
    return [l for l in text.splitlines() if re.search(r'\berror\b', l)] or text.splitlines()[-5:]


def step_compile(o):
    units, link, libs = load_plan((o.cl_more or '').split())
    base = compiler_id(o)
    if o.objects:
        units = [u for u in units if re.search(o.objects, u.name) or u.pch == 'Yc']
    pch = next(u for u in units if u.pch == 'Yc')
    todo = [u for u in units if not up_to_date(u, base)]
    if pch in todo:
        todo = [u for u in units if u in todo or u.pch == 'Yu']
        if not o.dry_run:
            for u in todo:
                (ROOT / (u.obj[:-4] + '.json')).unlink(missing_ok=True)
    if o.dry_run:
        (LINK / 'objects.txt').parent.mkdir(parents=True, exist_ok=True)
        (LINK / 'objects.txt').write_text(''.join(f'{u.obj}\t{u.kind or "hand"}\t{" ".join(u.sources)}\n' for u in units))
        missing = sorted({s for u in units for s in u.sources if not (ROOT / s).is_file()})
        say(f'  {len(units)} object files, {len(todo)} to compile, {len(units) - len(todo)} up to date, {len(missing)} source files missing {missing[:5]}')
        say(f'  list: {LINK / "objects.txt"}')
        return 'dry run'
    if not todo:
        return 'skipped'
    limit = o.jobs or os.cpu_count() or 4
    say(f'  {len(todo)} of {len(units)} files, up to {limit} at a time as memory allows. You may stop with Ctrl+C and go on later.')
    cost = {u: u.cost() for u in todo}
    # first the few that take very long (up to an hour), then by memory
    todo.sort(key=lambda u: (u is not pch, -cost[u][1] if cost[u][1] > LONG else 0, -cost[u][0]))
    total = sum(c[1] for c in cost.values())
    count, ready, begin, running, failed, said = len(todo), 0.0, time.time(), {}, [], 0.0
    n = later = 0
    try:
        while todo or running:
            for u, j in list(running.items()):
                code = j.poll()
                if code is None:
                    continue
                peak, seconds = j.peak(), time.time() - j.start
                j.close()
                del running[u]
                log = ROOT / (u.obj[:-4] + '.log')
                text = log.read_text(errors='replace')
                if code == 0:
                    finish_unit(u, base, seconds, peak)
                    n += 1
                    ready += cost[u][1]
                    left = (time.time() - begin) / ready * (total - ready)
                    if time.time() - said > 2 or n == count:
                        said = time.time()
                        say(f'  [{n}/{count}] {u.name}  {seconds:.0f} s, {peak >> 20} MB   ({len(running)} running, about {left / 60:.0f} min left)')
                elif re.search(r'C1060|C1002|C1076|C3859|C1085|out of (heap|memory)', text) or not text.strip().count('\n'):
                    if u.alone:
                        failed.append(u)
                    else:  # not enough memory: once more, alone
                        u.alone = True
                        cost[u] = (1e9, cost[u][1])
                        todo.append(u)
                        say(f'  {u.name}: not enough memory, again later on its own')
                else:
                    failed.append(u)
            if failed:
                todo.clear()
            if o.minutes and time.time() - begin > o.minutes * 60:
                later += len(todo)
                todo.clear()
            free = min(memory().free, memory().freeCommit) / 2**20 - 400
            commit = memory().freeCommit / 2**20 - 1500
            free -= sum(max(0.0, min(cost[u][0], 1e5) - j.peak() / 2**20) for u, j in running.items())
            while todo and len(running) < limit and pch not in running and not any(u.alone for u in running):
                u = next((u for u in todo if not running or cost[u][0] <= free), None)
                if u is None and all(cost[r][1] > LONG for r in running):  # one ordinary file always runs beside the long ones
                    u = next((u for u in todo if cost[u][1] <= LONG and cost[u][0] <= min(1600, commit)), None)
                if u is None:
                    break
                todo.remove(u)
                running[u] = start_unit(o, u)
                free -= cost[u][0]
            time.sleep(0.05)
    finally:
        for j in running.values():
            j.close()
    if failed:
        logs = [ROOT / (u.obj[:-4] + '.log') for u in failed]
        raise Stop('\n'.join(f'{u.name} could not be compiled:\n' + '\n'.join('    ' + e[:300] for e in errors(l)[:4]) + f'\n    whole log: {l}' for u, l in zip(failed[:3], logs)))
    if later:
        raise Later(f'{later} files are left. Start the same command again to go on.')
    say(f'  {count} files in {(time.time() - begin) / 60:.1f} min')


# ---------------------------------------------------------------------------------------------------------------------
# link

EXE = LINK / 'SHC.exe'


def link_text(link, profile=None, more=()):
    to = f'out/{LINK.name}/SHC'
    head = ['/NOLOGO', '/LTCG', f'/OUT:{to}.exe', f'/MAP:{to}.map', f'/IMPLIB:{to}.lib', '/FORCE:MULTIPLE',
            '/MANIFEST', '"/MANIFESTUAC:level=\'asInvoker\' uiAccess=\'false\'"', '/MANIFEST:EMBED', '/STACK:33554432', '/SUBSYSTEM:CONSOLE',
            '/DYNAMICBASE', '/NXCOMPAT', '/MACHINE:X64']
    if profile:
        head += ['/USEPROFILE', f'"/PGD:{profile}"']
    return '\n'.join(head + list(more) + link) + '\n'


def step_link(o):
    units, link, libs = load_plan((o.cl_more or '').split())
    LINK.mkdir(parents=True, exist_ok=True)
    text = link_text(link, o.profile, (o.link_more or '').split())
    (LINK / 'SHC.rsp').write_text(text)
    if o.dry_run:
        objs = [l for l in link if l.endswith('.obj')]
        inlib = {m for l in libs.values() if isinstance(l, list) for m in l}
        lost = [u.obj for u in units if u.obj not in inlib and u.obj not in objs]
        say(f'  {len(objs)} objects and {len(link) - len(objs)} libraries for the linker, {len(inlib)} objects in {sum(isinstance(l, list) for l in libs.values())} own libraries; '
            f'{len(objs) - len(set(objs))} twice, {len(lost)} forgotten {lost[:3]}')
        say(f'  list: {LINK / "SHC.rsp"}')
        return 'dry run'
    base = compiler_id(o)
    old = [u.name for u in units if not up_to_date(u, base)]
    if old:
        raise Stop(f'{len(old)} files are not compiled yet ({", ".join(old[:3])} ...). Run the step compile first.')
    key = digest([text, base, {u.obj: unit_state(u) for u in units}, o.profile and filehash(o.profile)])
    if done(LINK.name, key) and EXE.exists():
        return 'skipped'
    env = vc_env(o)
    for n, members in libs.items():
        rsp = LINK / f'{n}.rsp'
        (LINK / f'{n}.lib').unlink(missing_ok=True)
        rsp.write_text('\n'.join(['/NOLOGO', '/MACHINE:X64', f'/OUT:out/{LINK.name}/{n}.lib'] + ([f'/DEF:{members}'] if isinstance(members, str) else members)))
        run([tool(o, 'lib'), '@' + str(rsp.relative_to(ROOT))], f'Library {n}', env=env)
    EXE.unlink(missing_ok=True)
    t, log = time.time(), LINK / 'link.log'
    job = Job([tool(o, 'link'), f'@out/{LINK.name}/SHC.rsp'], log, env)
    try:
        while job.poll() is None:
            time.sleep(0.2)
        peak = job.peak() >> 20
    finally:
        job.close()
    text = log.read_text(errors='replace')
    # raylib and Windows both have CloseWindow and ShowCursor; anything else defined twice is a mistake.
    twice = [l for l in text.splitlines() if 'LNK4006' in l and not re.search(r'LNK4006: (CloseWindow|ShowCursor) ', l)]
    if job.p.returncode or twice or not EXE.exists():
        EXE.unlink(missing_ok=True)
        raise Stop('Linking failed:\n' + '\n'.join('    ' + l[:300] for l in (twice or errors(log))[:8]) + f'\nThe whole log: {log}')
    finish(LINK.name, key)
    say(f'  {EXE}, {EXE.stat().st_size >> 20} MB, {time.time() - t:.0f} s, {peak} MB of memory')


# ---------------------------------------------------------------------------------------------------------------------
# package

LAUNCHER = OUT / 'launcher/SHC-Launcher.exe'


def version():
    m = re.search(r'#define SHC_LAUNCHER_VERSION "([^"]+)"', (ROOT / 'release/launcher/src/version.h').read_text())
    return m[1].replace(' ', '')


def build_launcher(o):
    src = ROOT / 'release/launcher/src'
    key = digest([tree(src), compiler_id(o)])
    if done('launcher', key) and LAUNCHER.exists():
        return
    (LAUNCHER.parent / 'obj').mkdir(parents=True, exist_ok=True)
    env, rel = vc_env(o), 'release/launcher/src'
    run([tool(o, 'rc'), '/nologo', '/i', rel, '/fo', 'out/launcher/obj/launcher.res', f'{rel}/launcher.rc'], 'The resources of the launcher', env=env)
    run([tool(o, 'cl'), *'/nologo /std:c++20 /O1 /MT /W4 /EHsc /utf-8 /permissive- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00'.split(),
         '/Foout/launcher/obj/', '/Feout/launcher/SHC-Launcher.exe', *[f'{rel}/{n}.cpp' for n in ('launcher', 'iso', 'report')], 'out/launcher/obj/launcher.res',
         *'user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib advapi32.lib dxgi.lib version.lib'.split(),
         *'/link /SUBSYSTEM:WINDOWS,6.01 /MANIFEST:NO /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /INCREMENTAL:NO'.split()], 'Building the launcher', env=env)
    finish('launcher', key)


def step_package(o):
    if not EXE.exists():
        raise Stop('The game is not linked yet.')
    build_launcher(o)
    target = OUT / ('SHC-' + version() + (f'-{o.name}' if o.name else ''))
    run([sys.executable, ROOT / 'release/package.py', '--exe', EXE, '--launcher', LAUNCHER, '--dlls', DEPS / 'ffmpeg/bin', '--names', ','.join(DLLS),
         '--licence', ROOT / 'LICENSE' if (ROOT / 'LICENSE').exists() else ROOT / 'src/LICENSE', '--out', target] + (['--zip'] if o.zip else []), 'The package', show=True)
    say(f'\nFinished: {target}\nStart SHC-Launcher.exe there. It contains code made from your discs: please do not pass it on.')


# ---------------------------------------------------------------------------------------------------------------------

def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--disc1', metavar='ISO', help='image of disc 1 (remembered after the first time)')
    p.add_argument('--disc2', metavar='ISO', help='image of disc 2 (only checked; the launcher needs it)')
    p.add_argument('--only', metavar='STEP', choices=STEPS, help='only this step: ' + ', '.join(STEPS))
    p.add_argument('--jobs', type=int, metavar='N', help='at most N compilers at a time (default: as many as processors and memory allow)')
    p.add_argument('--minutes', type=float, metavar='N', help='stop compiling after about N minutes; the same command goes on later')
    p.add_argument('--clean', action='store_true', help='forget results first: all but the downloads, or with --only those of that step')
    p.add_argument('--dry-run', action='store_true', help='do not compile and link, only write the lists of files')
    p.add_argument('--gen-from', metavar='FOLDER', help='for developers: take the translated files from FOLDER\\{game,vu1,iop} instead of making them')
    p.add_argument('--deps-from', metavar='FOLDER', help='for developers: look for downloads in FOLDER first (git repositories by name, the FFmpeg zip)')
    p.add_argument('--objects', metavar='REGEX', help='for developers: compile only object files whose name fits')
    p.add_argument('--name', help='for developers: a second build next to the first, in out\\obj-NAME, out\\link-NAME and out\\SHC-<version>-NAME')
    p.add_argument('--profile', metavar='PGD', help='for developers: use a compiler profile when linking')
    p.add_argument('--cl-more', metavar='OPTIONS', help='for developers: more compiler options, e.g. --cl-more="/Z7" (compiles everything again)')
    p.add_argument('--link-more', metavar='OPTIONS', help='for developers: more linker options, e.g. --link-more="/DEBUG /OPT:REF"')
    p.add_argument('--vs', metavar='FOLDER', help='folder of Visual Studio 2022, if it is not found')
    p.add_argument('--zip', action='store_true', help='also make a zip of the finished folder')
    o = p.parse_args()
    if os.name != 'nt':
        raise Stop('This builds a Windows program; it runs on Windows only.')
    if sys.version_info < (3, 11):
        raise Stop('Python 3.11 or newer is needed.  winget install -e --id Python.Python.3.13')
    STATE.mkdir(parents=True, exist_ok=True)
    remember = STATE / 'discs.json'
    for n in ('gen_from', 'deps_from', 'profile'):
        if getattr(o, n):
            setattr(o, n, os.path.abspath(getattr(o, n)))
    o.discs = {int(k): v for k, v in json.loads(remember.read_text()).items()} if remember.exists() else {}
    for n, v in ((1, o.disc1), (2, o.disc2)):
        if v:
            o.discs[n] = os.path.abspath(v)
    os.chdir(ROOT)
    if o.name:
        if not re.fullmatch(r'[\w.-]+', o.name):
            raise Stop('--name: only letters, digits, dot, dash and underscore')
        set_name(o.name)
    if o.clean:
        places = {'deps': [DEPS], 'disc': [DISC], 'gen': [GEN], 'compile': [OBJ], 'link': [LINK], 'package': [LAUNCHER.parent], 'check': []}
        for s in [o.only] if o.only else [s for s in STEPS if s != 'deps']:
            for d in places[s]:
                shutil.rmtree(d, ignore_errors=True)
    steps = [o.only] if o.only else STEPS
    begin = time.time()
    for s in steps:
        if o.dry_run and s == 'package':
            continue
        say(f'== {STEPS.index(s) + 1} of {len(STEPS)}: {s} ({ABOUT[s]})')
        t = time.time()
        r = globals()['step_' + s](o)
        if s == 'check':
            remember.write_text(json.dumps(o.discs))
        say(f'  {"already done" if r == "skipped" else r or "done"}' + (f', {time.time() - t:.0f} s' if r != 'skipped' else ''))
    if not o.only and not o.dry_run:
        say(f'The build took {(time.time() - begin) / 60:.0f} minutes.')


if __name__ == '__main__':
    try:
        main()
    except Stop as e:
        print(f'\n{"" if e.code == 3 else "STOPPED: "}{e}', file=sys.stderr)
        sys.exit(e.code)
    except KeyboardInterrupt:
        print('\nStopped. Start the same command again to go on.', file=sys.stderr)
        sys.exit(130)
