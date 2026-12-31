"""Call stacks of the threads of a running or frozen game, busy threads first. Each thread is held for a moment per sample.

  py tools/dev/debug/stacks.py 1234 out/link/SHC.map              the threads that work, 5 samples each
  py tools/dev/debug/stacks.py 1234 out/link/SHC.map --all        also those that wait (for a freeze)

A freeze with a busy thread "game": the game's code goes round in a loop; debug/look.py --threads tells where in the game.
A freeze with no busy thread: two threads wait for each other; --all shows both."""
import collections
import ctypes as C
import sys
import time
from ctypes import wintypes as T
from pathlib import Path
sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
import common as c
import symbols

K, D = C.WinDLL('kernel32', use_last_error=True), C.WinDLL('dbghelp', use_last_error=True)
H, V, Q, W = T.HANDLE, C.c_void_p, C.c_ulonglong, T.DWORD


class ModuleInfo(C.Structure):
    _fields_ = [('base', V), ('size', W), ('entry', V)]


class Address(C.Structure):
    _fields_ = [('offset', Q), ('segment', T.WORD), ('mode', W)]


class Frame(C.Structure):
    _fields_ = [('pc', Address), ('back', Address), ('frame', Address), ('stack', Address), ('store', Address), ('table', V), ('params', Q * 4), ('far', T.BOOL),
                ('virtual', T.BOOL), ('reserved', Q * 3), ('help', C.c_ubyte * 256)]


K.OpenProcess.restype = K.OpenThread.restype = H
for f, a in (('SuspendThread', [H]), ('ResumeThread', [H]), ('GetThreadContext', [H, V]), ('GetThreadTimes', [H] + [C.POINTER(Q)] * 4),
             ('K32EnumProcessModulesEx', [H, V, W, C.POINTER(W), W]), ('K32GetModuleFileNameExW', [H, V, T.LPWSTR, W]),
             ('K32GetModuleInformation', [H, V, C.POINTER(ModuleInfo), W])):
    getattr(K, f).argtypes = a
K.SuspendThread.restype = W
D.SymInitializeW.argtypes = [H, T.LPCWSTR, T.BOOL]
D.SymFunctionTableAccess64.argtypes, D.SymFunctionTableAccess64.restype = [H, Q], V
D.SymGetModuleBase64.argtypes, D.SymGetModuleBase64.restype = [H, Q], Q
D.StackWalk64.argtypes = [W, H, H, C.POINTER(Frame), V, V, V, V, V]


def modules(h):
    a, n, out = (V * 1024)(), W(), []
    K.K32EnumProcessModulesEx(h, a, C.sizeof(a), C.byref(n), 3)
    for m in a[:n.value // 8]:
        i, name = ModuleInfo(), C.create_unicode_buffer(400)
        K.K32GetModuleInformation(h, m, C.byref(i), C.sizeof(i))
        K.K32GetModuleFileNameExW(h, m, name, 400)
        out.append((i.base, i.size, Path(name.value).name))
    return out


def main():
    p = c.parser(__doc__)
    p.add_argument('pid', type=int)
    p.add_argument('map')
    p.add_argument('--samples', type=int, default=5)
    p.add_argument('--all', action='store_true')
    o = p.parse_args()
    m = symbols.Map(o.map)
    h = K.OpenProcess(0x1F0FFF, False, o.pid)
    if not h:
        raise c.Stop(f'Process {o.pid} cannot be opened (error {C.get_last_error()}).')
    places = modules(h)
    D.SymSetOptions(4)
    D.SymInitializeW(h, None, True)

    def where(pc):
        for base, size, name in places:
            if base <= pc < base + size:
                if name.lower().endswith('.exe'):
                    f, far = m.name(pc - base)
                    return f'{f[:100]}+{far:x}'
                return f'{name}+{pc - base:x}'
        return f'? {pc:x}'

    def used(t):
        a = [Q() for _ in range(4)]
        K.GetThreadTimes(t, *map(C.byref, a))
        return a[2].value + a[3].value

    raw = C.create_string_buffer(1232 + 16)
    context = (C.addressof(raw) + 15) & ~15

    def stack(t):
        if K.SuspendThread(t) == 0xFFFFFFFF:
            return ['has ended']
        try:
            C.memset(context, 0, 1232)
            C.c_uint.from_address(context + 0x30).value = 0x10000B
            if not K.GetThreadContext(t, context):
                return [f'no registers (error {C.get_last_error()})']
            f, value = Frame(), lambda at: Q.from_address(context + at).value
            f.pc.offset, f.stack.offset, f.frame.offset = value(0xF8), value(0x98), value(0xA0)
            f.pc.mode = f.stack.mode = f.frame.mode = 3
            out = []
            while len(out) < 24 and D.StackWalk64(0x8664, h, t, C.byref(f), context, None, D.SymFunctionTableAccess64, D.SymGetModuleBase64, None) and f.pc.offset:
                out.append(f.pc.offset)
            return out
        finally:
            K.ResumeThread(t)

    names = {t: n for t, (n, _) in c.threads(o.pid).items()}
    held = {t: K.OpenThread(0x1FFFFF, False, t) for t in names}
    before = {t: used(x) for t, x in held.items() if x}
    time.sleep(1)
    busy = {t: (used(held[t]) - b) / 1e5 for t, b in before.items()}
    for t in sorted(busy, key=busy.get, reverse=True):
        if busy[t] < 1 and not o.all:
            continue
        seen = collections.Counter()
        for _ in range(o.samples if busy[t] >= 1 else 1):
            seen[tuple(stack(held[t]))] += 1
            time.sleep(0.05)
        print(f'== thread {t} {names[t]}: {busy[t]:.0f}% of a core')
        for s, n in seen.most_common(4):
            print(f'  {n}x ' + ' < '.join(where(x) if isinstance(x, int) else x for x in s))


if __name__ == '__main__':
    c.main(main)
