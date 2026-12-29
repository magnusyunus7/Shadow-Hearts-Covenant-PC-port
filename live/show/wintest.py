"""wintest.py <build>: the game's own window (muted test copy): panel, F1, sizes, minimised, restored, closed; a picture and the draw rate of each step"""
import sys,os,time,subprocess,re,ctypes as C
from ctypes import wintypes as T
from pathlib import Path
H=Path(__file__).resolve().parent; W=H.parent; G=W/'vulkan-prototype'/'game'; U=C.WinDLL('user32'); U.SetProcessDPIAware()
U.PostMessageW.argtypes=[T.HWND,T.UINT,C.c_size_t,C.c_ssize_t]; U.SetWindowPos.argtypes=[T.HWND,T.HWND,C.c_int,C.c_int,C.c_int,C.c_int,T.UINT]; U.ShowWindow.argtypes=[T.HWND,C.c_int]
b=sys.argv[1]; extra='PS2X_ERROR_BOX=0'+(';'+sys.argv[2] if len(sys.argv)>2 else ''); tag=sys.argv[3] if len(sys.argv)>3 else 'w'
(G/'bench'/'pad.txt').write_text('')
r=subprocess.run(['powershell','-NoProfile','-ExecutionPolicy','Bypass','-File',str(W/'claude-padscript'/'bench.ps1'),'-secs','0','-exe',f'ps2EntryRunner.vulkan-{b}.exe','-launcher',f'run-{b}-test.cmd','-extra',extra],stdout=open(H/'win'/'boot.txt','w'),stderr=subprocess.STDOUT,stdin=subprocess.DEVNULL)
pid=int(re.search(r'started pid (\d+)',(H/'win'/'boot.txt').read_text(errors='replace'))[1]); wins=[]
@C.WINFUNCTYPE(T.BOOL,T.HWND,T.LPARAM)
def cb(h,_):
    p=T.DWORD(); U.GetWindowThreadProcessId(h,C.byref(p)); r=T.RECT(); U.GetWindowRect(h,C.byref(r))
    if p.value==pid and U.IsWindowVisible(h) and r.right-r.left>100: wins.append(h)
    return True
U.EnumWindows(cb,0); h=wins[0]; log=G/'bench'/'run.log'; pos=0
def step(name,secs=11,shot=True):
    global pos
    time.sleep(1); pos=log.stat().st_size; time.sleep(secs); t=log.read_bytes()[pos:].replace(b'\0',b'').decode('utf-8','replace')
    s=subprocess.run([sys.executable,'-I',str(H/'winshot.py'),str(H/'win'/f'{tag}-{name}.png')],capture_output=True,text=True).stdout.strip() if shot else ''
    print('%-10s drawn/s %s vblanks %s iconic %d | %s'%(name,re.findall(r'window drawn ([\d.]+)',t),re.findall(r'guest_vblank_per_s=([\d.]+)',t),U.IsIconic(h),s),flush=True)
def f1(): U.PostMessageW(h,0x100,0x70,0x003B0001); time.sleep(.15); U.PostMessageW(h,0x101,0x70,0xC03B0001-(1<<32))
try:
    step('start'); f1(); step('f1-off'); f1(); step('f1-on'); f1(); time.sleep(.5)
    U.SetWindowPos(h,None,60,60,1300,900,0x14); step('big'); U.SetWindowPos(h,None,60,60,500,420,0x14); step('small',6)
    U.ShowWindow(h,6); step('minimised',11,False); U.ShowWindow(h,9); step('restored')
    U.PostMessageW(h,0x10,0,0); t=time.time()
    while time.time()-t<20 and str(pid) in subprocess.run(['tasklist','/FI',f'PID eq {pid}','/NH'],capture_output=True,text=True).stdout: time.sleep(.3)
    print('closed after %.1f s'%(time.time()-t))
finally:
    if str(pid) in subprocess.run(['tasklist','/FI',f'PID eq {pid}','/NH'],capture_output=True,text=True).stdout: print('still running, stopped'); subprocess.run(['taskkill','/F','/PID',str(pid)],capture_output=True)
