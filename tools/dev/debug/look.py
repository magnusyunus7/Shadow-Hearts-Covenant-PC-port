"""Looks into a running or frozen game from outside. It only reads; the game goes on.

  py tools/dev/debug/look.py 1234 --threads                    the game's own threads: state, what each waits for, program counter, return address
  py tools/dev/debug/look.py 1234 --registers 290f00 291200    all registers of threads whose program counter lies between two addresses
  py tools/dev/debug/look.py 1234 --ram out/test/a.ram --iop out/test/a.iop    copies of the 32 MB main memory and of the 2 MB of the sound processor
  py tools/dev/debug/look.py 1234 --words 10230c 8             eight words of the main memory

1234 = process id (Task Manager, "Details"; the test tools print it). Next: debug/stacks.py for the program's real threads and
debug/disasm.py for the game code at an address. The copies hold code of the disc: never put them into the repository."""
import ctypes as C
import struct
import sys
from ctypes import wintypes as T
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import common as c

GP = struct.pack('<I', 0x4479F0)  # the game's global pointer: the same in every one of its threads
NAMES = 'zr at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra'.split()
STATES = ('RUN', 'READY', 'WAIT', 'WAITSUS', 'SUSP', 'DORMANT')
WAITS = ('-', 'sleep', 'semaphore', 'event flag', 'vsync', 'external', 'mpeg')
RAM = 32 << 20


class Region(C.Structure):
    _fields_ = [('base', C.c_ulonglong), ('allocation', C.c_ulonglong), ('allocation_protect', T.DWORD), ('partition', T.WORD), ('size', C.c_ulonglong),
                ('state', T.DWORD), ('protect', T.DWORD), ('type', T.DWORD)]


class Process:
    def __init__(self, pid):
        k = self.k = C.WinDLL('kernel32', use_last_error=True)
        k.OpenProcess.restype = T.HANDLE
        k.VirtualQueryEx.argtypes, k.VirtualQueryEx.restype = [T.HANDLE, C.c_void_p, C.POINTER(Region), C.c_size_t], C.c_size_t
        k.ReadProcessMemory.argtypes = [T.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
        self.h = k.OpenProcess(0x410, False, pid)
        if not self.h:
            raise c.Stop(f'Process {pid} cannot be opened (error {C.get_last_error()}). Does it run?')

    def read(self, address, size):
        b, got = C.create_string_buffer(size), C.c_size_t()
        self.k.ReadProcessMemory(self.h, address, b, size, C.byref(got))
        return b.raw[:got.value]

    def regions(self, largest=1 << 40):
        """Private memory that can be read and written: (address, size)."""
        at, r = 0, Region()
        while self.k.VirtualQueryEx(self.h, at, C.byref(r), C.sizeof(r)):
            if r.state == 0x1000 and r.protect == 4 and r.type == 0x20000 and r.size < largest:
                yield r.base, r.size
            at = r.base + r.size


def contexts(d):
    """Places of register sets in a piece of memory: 32 registers of 16 bytes, then the program counter."""
    i = d.find(GP)
    while i >= 0:
        at = i - 28 * 16
        if i % 4 == 0 and at >= 0 and at + 516 <= len(d):
            pc, = struct.unpack_from('<I', d, at + 512)
            sp, = struct.unpack_from('<I', d, at + 29 * 16)
            if d[at:at + 8] == bytes(8) and 0x100000 <= pc < RAM and 0x100000 <= sp < RAM:
                yield at, pc
        i = d.find(GP, i + 1)


def registers(p, low, high):
    n = 0
    for base, size in p.regions(0x10000000):
        d = p.read(base, size)
        for at, pc in contexts(d):
            if low <= pc < high:
                n += 1
                print(f'pc {pc:x}\n   ' + ' '.join(f'{name}={struct.unpack_from("<Q", d, at + 16 * k)[0]:x}' for k, name in enumerate(NAMES)))
    print(f'{n} sets of registers with a program counter from {low:x} to {high:x}')


def threads(p):
    """A thread's record: entry, stack, stack size, gp, ... with its registers in the same piece of memory before it."""
    seen = {}
    for base, size in p.regions(0x1800000):
        d = p.read(base, size)
        i = d.find(GP)
        while i >= 0:
            if i % 4 == 0 and i >= 12 and i + 400 < len(d):
                entry, stack, length, _, _, _, _, first, now = struct.unpack_from('<9I', d, i - 12)
                if 0x100000 <= entry < RAM and 0x100000 <= stack < RAM and 0 < length <= 0x200000 and first < 128 and now < 128 and d[i + 24] < 6:
                    low = max(0, i - 2400)
                    piece = d[low:i + 160]
                    for at, pc in reversed([x for x in contexts(piece) if x[0] + low + 28 * 16 < i]):
                        r = [struct.unpack_from('<I', piece, at + 16 * k)[0] for k in range(32)]
                        tid = struct.unpack_from('<I', piece, at - 16)[0] if at >= 16 else 0
                        if 0 < tid < 256 and stack <= r[29] <= stack + length + 64:
                            seen[tid, at + low - i] = tid, d[i + 24], now, entry, pc, r, struct.unpack_from('<iI', d, i + 28)[1], d[i + 40:i + 96]
                            break
            i = d.find(GP, i + 1)
    for tid, state, priority, entry, pc, r, wakeups, w in sorted(seen.values(), key=lambda x: x[0]):
        k = next((j for j in range(0, 32, 4) if 0 < w[j] < 7), None)
        why = f'for {WAITS[w[k]]} {w[k + 8:k + 32].hex(" ", 4)}' if state == 2 and k is not None else ''
        print(f'thread {tid:2} {STATES[state]:7} priority {priority:3} entry {entry:06x} pc {pc:06x} ra {r[31]:06x} sp {r[29]:07x} v0 {r[2]:x} a0 {r[4]:x} '
              f'a1 {r[5]:x} s0 {r[16]:x} s1 {r[17]:x} wakeups {wakeups} {why}')
    print(f'{len(seen)} threads (the one that runs just now shows old registers)')


def program_start():
    """32 bytes of the game's program and their address, to find the main memory: read from your disc, not kept here."""
    name = c.build.BOOT[1][0]
    f = c.OUT / 'disc' / name
    d = (f if f.exists() else c.disc_folder(1) / name).read_bytes()
    entry, table = struct.unpack_from('<II', d, 24)
    _, offset, address = struct.unpack_from('<3I', d, table)
    return entry, d[offset + entry - address:][:32]


def main_memory(p):
    entry, want = program_start()
    for base, size in p.regions():
        if size >= RAM:
            for start in (0x40, 0, 0x10, 0x20, 0x30, 0x80, 0x1000):
                if p.read(base + start + entry, 32) == want:
                    return base + start
    raise c.Stop('The main memory was not found. Is this process the game, and has it loaded its program?')


def sound_memory(p):
    """The driver FIO.IRX lies at a fixed place there; 16 bytes of its code are looked for."""
    f = c.OUT / 'disc/MODULES/FIO.IRX'
    want = (f if f.exists() else c.disc_folder(1) / 'MODULES/FIO.IRX').read_bytes()[0x11D0:0x11E0]
    for base, size in p.regions():
        for at in range(0, size, 16 << 20):
            d = p.read(base + at, min(size - at, (16 << 20) + 16))
            i = d.find(want)
            while i >= 0:
                start = base + at + i - 0x46E40
                m = p.read(start, 2 << 20) if start >= base and start + (2 << 20) <= base + size else b''
                if len(m) == 2 << 20:
                    return m
                i = d.find(want, i + 1)
    raise c.Stop('The memory of the sound processor was not found (its drivers are loaded some seconds after the start).')


def main():
    p = c.parser(__doc__)
    p.add_argument('pid', type=int)
    p.add_argument('--threads', action='store_true')
    p.add_argument('--registers', nargs=2, metavar=('LOW', 'HIGH'))
    p.add_argument('--words', nargs=2, metavar=('ADDRESS', 'COUNT'))
    p.add_argument('--ram', metavar='FILE')
    p.add_argument('--iop', metavar='FILE')
    o = p.parse_args()
    if not (o.threads or o.registers or o.words or o.ram or o.iop):
        p.error('what to look at?')
    game = Process(o.pid)
    if o.threads:
        threads(game)
    if o.registers:
        registers(game, *(int(x, 16) for x in o.registers))
    if o.words:
        a, n = int(o.words[0], 16), int(o.words[1])
        d = game.read(main_memory(game) + a, n * 4)
        for i in range(0, len(d), 16):
            row = d[i:i + 16]
            print(f'{a + i:07x}  ' + ' '.join(f'{v:08x}' for v, in struct.iter_unpack('<I', row)) + '  ' + ''.join(chr(b) if 32 <= b < 127 else '.' for b in row))
    if o.ram:
        d = game.read(main_memory(game), RAM)
        Path(o.ram).write_bytes(d)
        print(f'{o.ram}: {len(d) >> 20} MB')
    if o.iop:
        Path(o.iop).write_bytes(sound_memory(game))
        print(f'{o.iop}: 2 MB')


if __name__ == '__main__':
    c.main(main)
