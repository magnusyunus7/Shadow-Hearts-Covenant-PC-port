# ovlscan.py SLUS_210.41 OVERLAY.BIN <generated dir> <file prefix> [out.txt]
# Finds code addresses in an overlay that something points at (JAL targets and lui/addiu constants in
# the main ELF and the overlay, 32-bit words in the overlay's data and the main ELF's data, static
# ctors; the same sources as C:/shc/scripts/ovlentries.py) that sit right after an unconditional
# jump (j, jr, b) and its delay slot, possibly followed by nop padding, so they can only be reached
# by a call through that pointer, and that the generated code has no entry for (no function start,
# no "case" label). Calling one of them stops the main thread with [guest-branch:missing-target].
# ovlentries.py only accepted addresses after `jr ra`, which misses code after a `j` (C++ adjustor
# thunks, jump stubs), e.g. 0x513600 and 0x4ecd30 in FIELD.
import re
import struct
import sys
from pathlib import Path

main = open(sys.argv[1], 'rb').read()
ov = open(sys.argv[2], 'rb').read()
gen = Path(sys.argv[3])
prefix = sys.argv[4]
magic, oid, la, tsz, dsz, bsz, c0, c1 = struct.unpack_from('<4sI6I', ov, 0)
H = 0x40
cs = la + H
ce = cs + tsz
ctors = [struct.unpack_from('<I', ov, c0 - la + 4 * i)[0] for i in range((c1 - c0) // 4)]
init = (min(ctors), c0) if ctors else None


def incode(a):
    return a % 4 == 0 and (cs <= a < ce or (init and init[0] <= a < init[1]))


def w(a):
    return struct.unpack_from('<I', ov, a - la)[0]


def is_uncond_jump(x):
    op = x >> 26
    if op == 2:                                   # j
        return True
    if op == 0 and (x & 0x3F) == 8:               # jr any
        return True
    if op == 4 and ((x >> 21) & 31) == 0 and ((x >> 16) & 31) == 0:   # beq zero,zero (b)
        return True
    if op == 1 and ((x >> 16) & 31) == 1 and ((x >> 21) & 31) == 0:   # bgez zero (b)
        return True
    return False


def after_jump(a):
    """True if a follows an unconditional jump + delay slot (and optional nop padding)."""
    p = a - 4
    while p >= cs and w(p) == 0:
        p -= 4
    if p < cs:
        return True
    # p is the last non-zero word: either the jump itself (delay slot was a nop) or its delay slot.
    if is_uncond_jump(w(p)) and p + 4 < a:
        return True
    return p - 4 >= cs and is_uncond_jump(w(p - 4))


def scan_code(blob, off, va, n):
    out = set()
    lui = {}
    for i in range(n // 4):
        x = struct.unpack_from('<I', blob, off + i * 4)[0]
        op = x >> 26
        if op == 3:
            out.add(((va + i * 4) & 0xF0000000) | ((x & 0x3FFFFFF) << 2))
        rt = (x >> 16) & 31
        rs = (x >> 21) & 31
        imm = x & 0xFFFF
        if op == 0xF:
            lui[rt] = (imm << 16, i)
        elif op in (9, 0xD) and rs in lui and i - lui[rs][1] < 16:
            v = lui[rs][0] + ((imm - 0x10000) if (op == 9 and imm & 0x8000) else imm)
            out.add(v & 0xFFFFFFFF)
    return out


def scan_data(blob, off, n):
    return {struct.unpack_from('<I', blob, off + i * 4)[0] for i in range(n // 4)}


cand = set()
MO, MV = 0x100, 0x200000
cand |= scan_code(main, MO, MV, 0x416F80 - MV)
cand |= scan_data(main, MO + 0x416F80 - MV, min(0x45EA80, MV + len(main) - MO) - 0x416F80)
cand |= scan_code(ov, H, cs, tsz)
if init:
    cand |= scan_code(ov, init[0] - la, init[0], init[1] - init[0])
cand |= scan_data(ov, H + tsz, dsz)
cand |= set(ctors)

entries = set()
for f in gen.glob(prefix + '*.cpp'):
    m = re.search(r'sub_([0-9A-F]{8})_', f.name)
    if m:
        entries.add(int(m.group(1), 16))
    t = f.read_text(errors='replace')
    entries.update(int(c, 16) for c in re.findall(r'case 0x([0-9a-fA-F]+)u:', t))
    entries.update(int(c, 16) for c in re.findall(r'\bentry_[0-9a-f]+_0x([0-9a-f]+)\b', t))

missing = sorted(a for a in cand if incode(a) and a not in entries and after_jump(a))
print(f'{sys.argv[2]}: id={oid} code {cs:#x}-{ce:#x}, {len(entries)} entries, '
      f'{len(missing)} pointed-at addresses after a jump with no entry')
for a in missing:
    p = a - 4
    while w(p) == 0:
        p -= 4
    print(f'  {a:#x}  (prev non-zero {p:#x}: {w(p):08x})')
if len(sys.argv) > 5:
    open(sys.argv[5], 'w').write(''.join(f'{a:#x}\n' for a in missing))
