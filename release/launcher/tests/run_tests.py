# Tests of SHC-Launcher.exe with a dummy game. Reads the real discs, never writes there; test copies
# go to tests\run and are deleted at the end. python tests\run_tests.py [cli|logs|gui]
# The two images and folders with their files (disc1, disc2) come from the environment: SHC_ISO1, SHC_ISO2, SHC_FILES.
import ctypes, os, shutil, subprocess, sys, time, struct
from ctypes import wintypes as wt
sys.stdout.reconfigure(encoding='utf-8')
HERE = os.path.dirname(os.path.abspath(__file__)); TOP = os.path.dirname(HERE); RUN = os.path.join(HERE, 'run')
ISO = [os.environ['SHC_ISO1'], os.environ['SHC_ISO2']]; FILES = os.environ['SHC_FILES']; ISODIR = os.path.dirname(ISO[0])
bad = 0
def check(name, ok, info=''):
    global bad
    bad += not ok
    print(('ok    ' if ok else 'FAIL  ') + name + (('  | ' + str(info).strip().replace('\n', ' / ')[:300]) if info != '' else ''), flush=True)
def package(name, exe='SHC-Launcher.exe', game=True):
    d = os.path.join(RUN, name); os.makedirs(os.path.join(d, 'game'), exist_ok=True)
    shutil.copy(os.path.join(TOP, exe) if exe == 'SHC-Launcher.exe' else os.path.join(HERE, exe), os.path.join(d, 'SHC-Launcher.exe'))
    if game: shutil.copy(os.path.join(HERE, 'DummyGame.exe'), os.path.join(d, 'game', 'SHC.exe'))
    return d
def run(d, *args, env=None, timeout=60):
    e = dict(os.environ); e.update(env or {})
    p = subprocess.run([os.path.join(d, 'SHC-Launcher.exe'), *args], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=e, timeout=timeout)
    return p.returncode, p.stdout.decode('utf-8', 'replace')
def private(t):   # lines that still hold the folder, the user or the computer name
    words = [RUN.lower(), ISODIR.lower(), '\\' + os.environ['USERNAME'].lower(), '\\' + os.environ['COMPUTERNAME'].lower()]
    return [l for l in t.split('\n') if any(w in l.lower().replace('/', '\\').replace('\\\\', '\\') for w in words)]
def text(*p): return open(os.path.join(*p), encoding='utf-8-sig', errors='replace').read()
def tree(d): return {os.path.relpath(os.path.join(r, f), d): os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(d) for f in fs}

def sparse_disc(name, patch=()):   # the first 12 MB of disc 1 in a file of the full size without using the space
    p = os.path.join(RUN, name); size = os.path.getsize(ISO[0])
    open(p, 'wb').close()
    subprocess.run(['fsutil', 'sparse', 'setflag', p], check=True, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, timeout=20)
    with open(ISO[0], 'rb') as f: b = bytearray(f.read(12 << 20))
    for at, data in patch: b[at:at+len(data)] = data
    with open(p, 'r+b') as f: f.write(b); f.truncate(size)
    return p

def cli():
    for name in ('plain', 'with space (x86) & 100%', 'Spiele für Zoë'):
        d = package(name)
        c, o = run(d, '--play', '1'); check(name + ': play without discs', c == 1001 and 'Not chosen' in o, o)
        for n in (1, 2):
            c, o = run(d, '--import', str(n), ISO[n-1]); check(f'{name}: import {n}', c == 0 and f'{[24, 28][n-1]} files copied' in o, o)
        c, o = run(d, '--import', '1', ISO[0]); check(name + ': import again copies nothing', c == 0 and ' 0 files' in o, o)
        for n in (1, 2):
            mine = tree(os.path.join(d, 'data', f'disc{n}')); ref = os.path.join(FILES, f'disc{n}')
            same = len(mine) == [24, 28][n-1] and all(open(os.path.join(d, 'data', f'disc{n}', f), 'rb').read() == open(os.path.join(ref, f), 'rb').read() for f in mine)
            check(f'{name}: disc {n} files equal the extracted ones', same, len(mine))
        c, o = run(d, '--play', '2', '--dry-run', env={'PS2X_JUNK': '1', 'ps2x_low': '1', 'SHC_JUNK': '1', 'MY_SECRET': 'hunter2'})
        t = text(d, 'logs', 'dry-run.txt'); part = t.split('game gets:')[1].split('other variables')[0]
        check(name + ': dry run', c == 0 and 'JUNK' not in part and 'ps2x_low' not in part and 'hunter2' not in t and 'MY_SECRET' in t and 'PS2X_START_DISC=2' in part and not os.path.exists(os.path.join(d, 'logs', 'game.log')), o)
        open(os.path.join(d, 'saves', 'mc0', 'keep.txt'), 'w').write('save')
        c, o = run(d, '--play', '1', env={'PS2X_JUNK': '1', 'DUMMY_CODE': '7'})
        t = text(d, 'logs', 'game.log') if name != 'Spiele für Zoë' else open(os.path.join(d, 'logs', 'game.log'), encoding='cp1252').read()
        check(name + ': play', c == 7 and 'code 7' in o and 'elf opens=1' in t and 'image opens=1' in t and 'card folder=1' in t and 'console window=0000000000000000' in t
              and 'stderr' in t and 'argc=2' in t and 'JUNK' not in t and 'START_DISC' not in t and 'PS2X_CD_ROOT_2' in t and 'ended with code 7' in t and 'cwd=<game folder>\\game' in t, o)
        check(name + ': no private name in the log', not private(t), private(t))
        t = text(d, 'logs', 'dry-run.txt'); check(name + ': no private name in dry-run.txt', not private(t), private(t))
        check(name + ': save untouched', open(os.path.join(d, 'saves', 'mc0', 'keep.txt')).read() == 'save' and os.path.isdir(os.path.join(d, 'saves', 'mc1')))
        if name == 'plain': print(t)
    d = os.path.join(RUN, 'plain')
    # start block exactly as ordered
    G = '<game folder>'; I = [p.replace(ISODIR, '<disc folder>') for p in ISO]
    want = {'PS2X_CD_IMAGE': I[0], 'PS2X_CD_IMAGE_2': I[1], 'PS2X_CD_ROOT_2': G + r'\data\disc2', 'PS2X_START_DISC': '2', 'PS2X_VULKAN_MC_ROOT': G + r'\saves\mc0', 'PS2X_GSDUMP': G + r'\captures\capture.bin',
            'PS2X_GS_VULKAN': 'amd', 'PS2X_GS_THREAD': '1', 'PS2X_GS_WORKERS': str(min(8, max(2, os.cpu_count() // 2))), 'PS2X_GS_QUEUE': '512', 'PS2X_GS_QUEUE_FORCE': '4096', 'PS2X_GS_SMALL_RUN_PIXELS': '2048', 'PS2X_GS_VULKAN_BATCH': '0',
            'PS2X_GS_BAND_SHIFT': '4', 'PS2X_GSDUMP_HISTORY': '0', 'PS2X_FRAME_PACE': '0', 'PS2X_EE_TIMER_REALTIME': '0', 'PS2X_IOP_TIMER_KEEP': '1', 'PS2X_AUDIO_TARGET_MS': '180', 'PS2X_AUDIO_STATS': '1', 'PS2X_FRAME_RATE_LOG': '1',
            'PS2X_GS_PARSTATS': '1', 'PS2X_ZONE_LOG': '0', 'PS2X_MUSIC_STOP_LOG': '1', 'PS2X_PANEL': 'never', 'PS2X_WINDOW': 'auto'}
    def gets(d): return dict(l.split('=', 1) for l in text(d, 'logs', 'dry-run.txt').split('game gets:')[1].split('other variables')[0].split('\n') if '=' in l)
    run(d, '--play', '2', '--dry-run', env={'PS2X_FULLSCREEN': '1'}); check('variables of "Play disc 2" exactly as ordered', gets(d) == want, set(gets(d).items()) ^ set(want.items()) or '')
    # settings by hand: [env], fullscreen, threads, quotes; kept after the launcher saves
    ini = os.path.join(d, 'settings.ini'); s = text(ini)
    s = s.replace('full_screen=0', 'full_screen=1').replace('drawing_threads=auto', 'drawing_threads=3').rstrip() + '\n; my note\nPS2X_AUDIO_TARGET_MS=250\nPS2X_GSDUMP=\nMY_NEW = a b=c\n'
    open(ini, 'w', encoding='utf-8').write(s)
    run(d, '--play', '1', '--dry-run'); g = gets(d)
    check('settings.ini values reach the game', g['PS2X_FULLSCREEN'] == '1' and g['PS2X_GS_WORKERS'] == '3' and g['PS2X_AUDIO_TARGET_MS'] == '250' and 'PS2X_GSDUMP' not in g and 'MY_NEW' in text(d, 'logs', 'dry-run.txt'))
    run(d, '--import', '1', ISO[0]); a = text(ini); run(d, '--import', '1', ISO[0]); check('settings.ini round trip', '; my note' in a and 'MY_NEW = a b=c' in a and 'drawing_threads=3' in a and 'full_screen=1' in a and text(ini) == a)
    # wrong files
    def imp(n, p, *words, d=d, env=None):
        before = tree(os.path.join(d, 'data')); c, o = run(d, '--import', str(n), p, env=env)
        check('refused: ' + os.path.basename(p) + f' as disc {n}', c == 1001 and all(w in o for w in words) and tree(os.path.join(d, 'data')) == before, o)
    imp(1, ISO[1], 'This is disc 2'); imp(2, ISO[0], 'This is disc 1'); imp(1, os.path.join(RUN, 'nothing.iso'), 'not found')
    def small(name, data):
        p = os.path.join(RUN, name); open(p, 'wb').write(data); return p
    for e in ('bin', 'cue', 'chd', 'zst', 'cso'): imp(1, small('disc.' + e, b'x' * 5000), 'convert it to ISO')
    imp(1, small('raw.iso', b'\0' + b'\xff' * 10 + b'\0' + b'x' * 60000), 'convert it to ISO'); imp(1, small('empty.iso', b''), 'not complete'); imp(1, small('noise.iso', os.urandom(100000)), 'not a PlayStation 2')
    with open(ISO[0], 'rb') as f: imp(1, small('short.iso', f.read(6 << 20)), 'not complete')
    e = package('fresh'); f0 = 842 * 2048
    imp(1, sparse_disc('europe.iso', [(f0, b'BOOT2 = cdrom0:\\SLES_528.89;1')]), 'Only the USA version', 'SLES_528.89', d=e)
    imp(1, sparse_disc('changed.iso', [(843 * 2048 + 5000, b'changed')]), 'changed or is damaged', d=e)
    imp(1, sparse_disc('диск.iso'), 'cannot use this path', d=e)
    check('no .part file left', not any(k.endswith('.part') for k in tree(e)))
    # more files: patterns, also beyond 4 GB of disc 2
    s = text(e, 'settings.ini') if os.path.exists(e + r'\settings.ini') else '[launcher]\n'
    open(e + r'\settings.ini', 'w').write('[launcher]\nextra_files=*.BIN, SHOP.PKB,DUMMY\n')
    c, o = run(e, '--import', '2', ISO[1]); t = tree(e + r'\data\disc2')
    ok = all(open(os.path.join(e, 'data', 'disc2', n), 'rb').read() == open(os.path.join(FILES, 'disc2', n), 'rb').read() for n in ('BATTLE.BIN', 'FIELD.BIN', 'OPENING.BIN', 'SHOP.PKB', 'DUMMY')) if c == 0 else False
    check('extra_files, disc 2 data beyond 4 GB', ok and len(t) == 33, o)
    p = e + r'\data\disc2\MODULES\FIO.IRX'; open(p, 'wb').write(b'short'); os.remove(e + r'\data\disc2\SYSTEM.CNF')
    c, o = run(e, '--import', '2', ISO[1]); check('only missing and wrong-size files are copied again', ' 2 files' in o, o)
    # logs
    for i in range(14): open(d + rf'\logs\game-202501{i+1:02d}-000000.log', 'w').write('x')
    open(d + r'\logs\game-notes.log', 'w').write('mine'); open(d + r'\captures\capture_1.bin', 'w').write('c')
    run(d, '--play', '1'); names = sorted(os.listdir(d + r'\logs')); old = [n for n in names if n[5:9].isdigit()]
    check('10 older logs kept, other files not touched', len(old) == 10 and 'game.log' in names and 'game-notes.log' in names, names)
    check('older captures put aside', any(n.endswith('_1.bin') and n.startswith('capture-') for n in os.listdir(d + r'\captures')), os.listdir(d + r'\captures'))
    # twice, crash
    e2 = dict(os.environ, DUMMY_MS='4000'); p = subprocess.Popen([d + r'\SHC-Launcher.exe', '--play', '1'], env=e2, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL); time.sleep(1.5)
    c, o = run(d, '--play', '1'); check('second start refused while one runs', c == 1002, o)
    c, o = run(os.path.join(RUN, 'with space (x86) & 100%'), '--play', '1'); check('another folder may run at the same time', c == 0, o)
    p.kill(); p.wait(); c, o = run(d, '--play', '1'); check('also when its launcher is gone', c == 1002, o)
    time.sleep(3.5); c, o = run(d, '--play', '1'); check('and allowed again afterwards', c == 0, o)
    c, o = run(d, '--play', '1', env={'DUMMY_CRASH': '1'}); check('crash is reported', c & 0xffffffff == 0xC0000005 and '0xC0000005' in o, o)
    c, o = run(d, '--play', '3'); check('wrong command line', c == 1000)
    # folders the game cannot use
    d3 = package('Игры 日本'); c, o = run(d3, '--play', '1'); check('letters outside the code page', c == 1001 and 'letters that the game cannot use' in o and 'Игры' in o, o)
    d4 = package('incomplete', game=False); c, o = run(d4, '--play', '1'); check('game missing', c == 1001 and 'unpack' in o, o)
    d5 = package('x' * 60 + '\\' + 'y' * 60); c, o = run(d5, '--play', '1'); check('path too long', c == 1001 and 'too long' in o, o)
    # checks of the PC (test build)
    h = package('hooks', 'SHC-Launcher-test.exe')
    c, o = run(h, '--import', '1', ISO[0], env={'SHCTEST_FAIL': 'disk'}); check('disk full', c == 1001 and 'free disk space' in o, o)
    run(h, '--import', '1', ISO[0])
    for what, word in (('windows', 'Windows 10'), ('cpu', 'AVX2, BMI2'), ('vulkan', 'driver'), ('runtime', 'vc_redist'), ('ram', '4 GB')):
        c, o = run(h, '--play', '1', '--dry-run', env={'SHCTEST_FAIL': what}); check('PC check ' + what, word in o and c == (0 if what == 'ram' else 1001), o)

def report(d):   # -> {name: text} of a new report file
    import zipfile, io
    c, o = run(d, '--report'); f = sorted(n for n in os.listdir(d + r'\logs') if n.startswith('report-'))[-1]
    z = zipfile.ZipFile(os.path.join(d, 'logs', f)); assert z.testzip() is None
    return c, o, {i.filename: z.read(i).decode('utf-8', 'replace') for i in z.infolist()}, os.path.getsize(os.path.join(d, 'logs', f))
def logs():
    U, PC, P = os.environ['USERNAME'], os.environ['COMPUTERNAME'], os.environ['USERPROFILE']
    d = package('Lögs of Zoë'); run(d, '--import', '1', ISO[0]); show = os.path.join(RUN, 'show.txt')
    c, o, z, n = report(d); check('report without a log', c == 0 and list(z) == ['settings.ini'] and 'no logs yet' in o, o)
    cases = [(d + r'\saves\mc0', r'<game folder>\saves\mc0'), (d.upper().replace('\\', '/') + '/GAME', '<game folder>/GAME'), ('"' + d.replace('\\', '\\\\') + r'\\x"', r'"<game folder>\\x"'),
             (ISO[0], '<disc folder>\\' + os.path.basename(ISO[0])), (P + r'\Desktop\a.txt', r'<user>\Desktop\a.txt'), (P.lower().replace('\\', '/') + '/x', '<user>/x'), ('at ' + P + ', end', 'at <user>, end'),
             (rf'D:\Users\{U}\x', r'D:\Users\<user>\x'), (f'E:/home/{U.upper()}', 'E:/home/<user>'), (rf'\\{PC}\share\x', r'\\<computer>\share\x'),
             (f'{U} {PC} mid:5 d:\\{U}x', f'{U} {PC} mid:5 d:\\{U}x'), (d + '2', None), (r'C:\Games\other', r'C:\Games\other')]
    open(show, 'wb').write(''.join(a + '\n' for a, _ in cases).encode('cp1252'))
    run(d, '--play', '1', env={'DUMMY_PRINT': show}); raw = open(d + r'\logs\game.log', 'rb').read(); t = raw.decode('cp1252')
    out = t.split('goes to stderr\r\n')[1].split('\n') if 'goes to stderr\r\n' in t else []
    for (a, b), got in zip(cases, out): 
        if b: check('cleaned: ' + b, got == b, got)
        else: check('a longer folder name is not taken for the package', '<game folder>' not in got, got)
    check('marked as done, no temporary file', raw.endswith(b'taken out of this log\n') and not [f for f in os.listdir(d + r'\logs') if f.endswith('.part')])
    # launcher killed while the game runs: the next start cleans
    e = dict(os.environ, DUMMY_MS='2500', DUMMY_PRINT=show); p = subprocess.Popen([d + r'\SHC-Launcher.exe', '--play', '1'], env=e, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL); time.sleep(1.2); p.kill(); p.wait()
    c, o, z, n = report(d); check('report while the game runs without its launcher: clean', c == 0 and private(open(d + r'\logs\game.log', encoding='cp1252').read()) and not [x for x in private(z['game.log']) if not x.endswith(('2', U + 'x'))], list(z))
    time.sleep(2); run(d, '--play', '1'); old = [f for f in os.listdir(d + r'\logs') if f.startswith('game-')]
    check('log left behind is cleaned at the next start', len(old) == 2 and all(not [x for x in private(open(os.path.join(d, 'logs', f), encoding='cp1252').read()) if not x.endswith(('2', U + 'x'))] for f in old), old)
    # big log
    with open(show, 'wb') as f:
        i = 0
        while f.tell() < 65000: f.write(f'[frame] {i} vblanks 59.9 audio ok 0123456789 abcdefghijklmnop\n'.encode()); i += 1
        f.write((d + '\\end\n').encode('cp1252'))
    run(d, '--play', '1'); s = time.time(); run(d, '--play', '1', env={'DUMMY_PRINT': show, 'DUMMY_TIMES': '2300'}, timeout=120); s = time.time() - s
    size = os.path.getsize(d + r'\logs\game.log'); import re
    seen = private_ = 0
    with open(d + r'\logs\game.log', 'rb') as f:
        for l in f: seen += l == b'<game folder>\\end\n'; private_ += b'\\Users\\' in l
    check('big log', size > 140e6 and seen == 2300 and private_ == 0, f'{size >> 20} MB, written and cleaned in {s:.1f} s')
    c, o, z, n = report(d); g = z['game.log']
    check('report: 3 logs, newest first, big one cut', c == 0 and len(z) == 4 and list(z)[0] == 'game.log' and len(g) < 2.4e6 and 'KB left out here' in g and g.startswith('[launcher] SHC-Launcher beta 1') and 'the game ended with code 0' in g and not any(private(x) for x in z.values()) and n < 7e6, (list(z), n, o))
    check('report: settings', 'disc1_image=<disc folder>' in z['settings.ini'], z['settings.ini'][:200])
    h = package('noamd', 'SHC-Launcher-test.exe'); run(h, '--import', '1', ISO[0])
    line = 'no AMD graphics chip'; run(h, '--play', '1', env={'SHCTEST_FAIL': 'amd'}); a = line in text(h, 'logs', 'game.log'); run(h, '--play', '1'); check('AMD line only without an AMD chip', a and line not in text(h, 'logs', 'game.log'))

u = ctypes.windll.user32
def windows(pid):
    out = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def f(h, _):
        i = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(i))
        if i.value == pid and u.IsWindowVisible(h): out.append(h)
        return True
    u.EnumWindows(f, 0); return out
def wtext(h):
    b = ctypes.create_unicode_buffer(2000); u.SendMessageTimeoutW(h, 13, 2000, b, 2, 3000, None); return b.value
def child(h, i): return u.GetDlgItem(h, i)
def click(h, i): u.PostMessageW(h, 0x111, i, child(h, i))
def until(f, s=15):
    end = time.time() + s
    while time.time() < end:
        r = f()
        if r: return r
        time.sleep(.05)
def box(p, main):
    def f():
        for h in windows(p.pid):
            if h != main and child(h, 0xFFFF): return h
    h = until(f); 
    if not h: return ''
    t = wtext(child(h, 0xFFFF)); u.PostMessageW(h, 0x111, 2, 0); u.PostMessageW(h, 0x111, 1, 0); until(lambda: not u.IsWindow(h)); return t
def choose(p, main, disc, path):   # Browse... and the Windows file dialog
    click(main, 1002 + disc)
    def f():
        for h in windows(p.pid):
            if h != main and child(h, 1148): return h
    h = until(f); time.sleep(.5); u.SendMessageW(child(h, 1148), 12, 0, ctypes.c_wchar_p(path)); u.PostMessageW(h, 0x111, 1, 0); until(lambda: not u.IsWindow(h))
def shot(h, name):
    ps = f'''Add-Type -AssemblyName System.Drawing; Add-Type -Name W -Namespace N -MemberDefinition '[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f); [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, int[] r); [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();'
[void][N.W]::SetProcessDPIAware(); $r = New-Object int[] 4; [void][N.W]::GetWindowRect([IntPtr]{h}, $r); $b = New-Object Drawing.Bitmap ($r[2]-$r[0]), ($r[3]-$r[1]); $g=[Drawing.Graphics]::FromImage($b); $dc=$g.GetHdc(); [void][N.W]::PrintWindow([IntPtr]{h}, $dc, 2); $g.ReleaseHdc($dc); $b.Save('{os.path.join(RUN, name)}')'''
    subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', ps], stdin=subprocess.DEVNULL, timeout=60)
def close_folder(part):   # closes the Explorer window that the button opened
    ps = f"$n=0; for ($i=0; $i -lt 20 -and !$n; $i++) {{ Start-Sleep -Milliseconds 500; foreach ($w in @((New-Object -ComObject Shell.Application).Windows())) {{ if ($w -and [uri]::UnescapeDataString([string]$w.LocationURL) -like '*{part}*/logs') {{ $w.Quit(); $n++ }} }} }}; \"folder windows opened and closed: $n\""
    return subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', ps], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, timeout=60).stdout.decode().strip()
def start(d, env=None):
    e = dict(os.environ); e.update(env or {}); p = subprocess.Popen([d + r'\SHC-Launcher.exe'], env=e, stdin=subprocess.DEVNULL)
    return p, until(lambda: next((h for h in windows(p.pid) if child(h, 1009)), None))
def gui():
    procs = []
    try:
        d = package('gui test ä'); p, w = start(d, {'DUMMY_MS': '3000', 'DUMMY_WINDOW': '1', 'DUMMY_CODE': '9'}); procs.append(p)
        st = lambda i=1013: wtext(child(w, i)); en = lambda i: bool(u.IsWindowEnabled(child(w, i)))
        check('window opens, Play off', w and not en(1009) and not en(1010), st()); shot(w, 'shot-empty.png')
        p2 = subprocess.Popen([d + r'\SHC-Launcher.exe'], stdin=subprocess.DEVNULL); check('a second window is not opened', p2.wait(10) == 1002)
        choose(p, w, 1, ISO[1]); t = box(p, w); check('Browse: swapped disc', 'This is disc 2' in t and not en(1009), t)
        choose(p, w, 1, ISO[0]); check('Browse: disc 1', until(lambda: en(1009)) and st(1005) == 'Ready.' and not en(1010), st())
        choose(p, w, 2, ISO[1]); check('Browse: disc 2', until(lambda: en(1010)) and st(1006) == 'Ready.', st())
        u.SendMessageW(child(w, 1007), 0xF5, 0, 0); u.SendMessageW(child(w, 1008), 0x14E, 4, 0); u.SendMessageW(w, 0x111, 1008 | 1 << 16, child(w, 1008)); time.sleep(.3)
        s = text(d, 'settings.ini'); check('settings are saved', 'full_screen=1' in s and 'drawing_threads=5' in s and ISO[1] in s); shot(w, 'shot-ready.png')
        click(w, 1009); check('minimised while the game runs', until(lambda: u.IsIconic(w)) and not en(1009), st())
        t = box(p, w); check('back after an error, with the log named', 'code 9' in t and 'game.log' in t and not u.IsIconic(w) and until(lambda: en(1009)), t)
        click(w, 1016); check('report button', until(lambda: 'In it: the last log and your settings' in st()), st()); shot(w, 'shot-report.png')
        print(close_folder('gui test'))
        g = open(d + r'\logs\game.log', encoding='cp1252').read(); check('game got the settings', 'PS2X_FULLSCREEN=1' in g and 'PS2X_GS_WORKERS=5' in g)
        u.PostMessageW(w, 0x10, 0, 0); check('closes', p.wait(10) == 0)
        s = text(d, 'settings.ini').replace('extra_files=', 'extra_files=*'); open(d + r'\settings.ini', 'w', encoding='utf-8').write(s)
        p, w = start(d); procs.append(p); check('settings are back; "everything" starts by itself', until(lambda: 'Copying' in st() and ' MB' in st()) and u.IsDlgButtonChecked(w, 1007) == 1 and u.SendMessageW(child(w, 1008), 0x147, 0, 0) == 4, st())
        time.sleep(1); shot(w, 'shot-copy.png'); t = st(); click(w, 1015)
        ok = until(lambda: 'Press' in st()); part = [f for f in tree(d) if f.endswith('.part')]; check('Cancel', ok and not part and not en(1009), t)
        click(w, 1015); until(lambda: 'Copying' in st()); time.sleep(.5); u.PostMessageW(w, 0x10, 0, 0); check('closing while it copies', p.wait(10) == 0 and not [f for f in tree(d) if f.endswith('.part')])
        s = text(d, 'settings.ini').replace('extra_files=*', 'extra_files=').replace(ISO[1], ISO[1] + '.gone.iso'); open(d + r'\settings.ini', 'w', encoding='utf-8').write(s)
        p, w = start(d); procs.append(p); check('image moved away: said so, disc 1 still works', until(lambda: 'Disc 2: The image file was not found' in st()) and until(lambda: en(1009)) and not en(1010), st()); u.PostMessageW(w, 0x10, 0, 0); p.wait(10)
        h = package('few cores', 'SHC-Launcher-test.exe'); p, w = start(h, {'SHCTEST_FAIL': 'cores'}); procs.append(p); b = ctypes.create_unicode_buffer(200); u.SendMessageW(child(w, 1008), 0x148, 0, b)
        check('fewer than 4 cores: warning, 2 threads', 'fewer than 4 processor cores' in st() and b.value == 'Automatic (2)', st()); shot(w, 'shot-cores.png'); u.PostMessageW(w, 0x10, 0, 0); p.wait(10)
        print('copied so far', sum(tree(d + r'\data').values()) >> 20, 'MB')
    finally:
        for q in procs:
            if q.poll() is None: q.kill()
if __name__ == '__main__':
    what = sys.argv[1:] or ['cli', 'logs', 'gui']
    os.makedirs(RUN, exist_ok=True)
    if 'cli' in what: cli()
    if 'logs' in what: logs()
    if 'gui' in what: gui()
    keep = [f for f in os.listdir(RUN) if f.endswith('.png')]
    for f in keep: shutil.move(os.path.join(RUN, f), os.path.join(HERE, f))
    shutil.rmtree('\\\\?\\' + RUN); print('failures:', bad)
