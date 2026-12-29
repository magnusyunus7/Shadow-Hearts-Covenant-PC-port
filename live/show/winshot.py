"""winshot.py <out.png>: picture of the running game's window only (PrintWindow), nothing else of the screen"""
import sys,ctypes as C
from ctypes import wintypes as T
from PIL import Image
U=C.WinDLL('user32'); G=C.WinDLL('gdi32'); K=C.WinDLL('kernel32'); U.SetProcessDPIAware()
for f in (U.GetDC,G.CreateCompatibleDC,G.CreateCompatibleBitmap,G.SelectObject,K.OpenProcess): f.restype=C.c_void_p
U.GetDC.argtypes=[T.HWND]; G.CreateCompatibleDC.argtypes=[C.c_void_p]; G.CreateCompatibleBitmap.argtypes=[C.c_void_p,C.c_int,C.c_int]; G.SelectObject.argtypes=[C.c_void_p]*2; U.PrintWindow.argtypes=[T.HWND,C.c_void_p,T.UINT]; G.GetDIBits.argtypes=[C.c_void_p,C.c_void_p,T.UINT,T.UINT,C.c_void_p,C.c_void_p,T.UINT]; K.QueryFullProcessImageNameW.argtypes=[C.c_void_p,T.DWORD,C.c_wchar_p,C.POINTER(T.DWORD)]; K.CloseHandle.argtypes=[C.c_void_p]
found=[]
@C.WINFUNCTYPE(T.BOOL,T.HWND,T.LPARAM)
def cb(h,_):
    p=T.DWORD(); U.GetWindowThreadProcessId(h,C.byref(p)); q=K.OpenProcess(0x1000,False,p.value); n=T.DWORD(500); b=C.create_unicode_buffer(500)
    if q:
        K.QueryFullProcessImageNameW(q,0,b,C.byref(n)); K.CloseHandle(q); r=T.RECT(); U.GetClientRect(h,C.byref(r))
        if 'ps2EntryRunner' in b.value and U.IsWindowVisible(h) and r.right>300: found.append((h,r.right,r.bottom))
    return True
U.EnumWindows(cb,0)
if not found: raise SystemExit('no game window')
h,w,t=found[0]; d=U.GetDC(None); m=G.CreateCompatibleDC(d); b=G.CreateCompatibleBitmap(d,w,t); G.SelectObject(m,b); U.PrintWindow(h,m,3)
class BI(C.Structure): _fields_=[('s',T.DWORD),('w',C.c_long),('h',C.c_long),('p',T.WORD),('b',T.WORD),('c',T.DWORD),('i',T.DWORD),('x',C.c_long),('y',C.c_long),('u',T.DWORD),('v',T.DWORD)]
i=BI(40,w,-t,1,32,0,0,0,0,0,0); o=C.create_string_buffer(w*t*4); G.GetDIBits(m,b,0,t,o,C.byref(i),0); im=Image.frombuffer('RGB',(w,t),o.raw,'raw','BGRX',0,1); im.save(sys.argv[1]); print(w,t,'mean brightness',sum(im.convert('L').resize((64,36)).get_flattened_data())/2304)
