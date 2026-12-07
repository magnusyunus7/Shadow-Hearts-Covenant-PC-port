# mainscan.py SLUS_210.41 <runner dir> FIELD.BIN BATTLE.BIN OPENING.BIN
# ovlscan.py for the main program's own code (0x200000-0x416F80): addresses that something points
# at (JAL targets and lui/addiu constants in main and overlay code, 32-bit words in main and overlay
# data) that sit right after an unconditional jump (j, jr, b) and its delay slot (optionally nop
# padding), and that the generated code (runner sub_*.cpp and the ZMAIN bank) has no entry for.
import re
import struct
import sys
from pathlib import Path

main = open(sys.argv[1], 'rb').read()
runner = Path(sys.argv[2])
MO, MV = 0x100, 0x200000
CS, CE = MV, 0x416F80


def w(a):
    return struct.unpack_from('<I', main, a - MV + MO)[0]


def is_uncond_jump(x):
    op = x >> 26
    return (op == 2 or (op == 0 and (x & 0x3F) == 8) or
            (op == 4 and ((x >> 21) & 31) == 0 and ((x >> 16) & 31) == 0) or
            (op == 1 and ((x >> 16) & 31) == 1 and ((x >> 21) & 31) == 0))


def after_jump(a):
    p = a - 4
    while p >= CS and w(p) == 0:
        p -= 4
    if p < CS:
        return True
    if is_uncond_jump(w(p)) and p + 4 < a:
        return True
    return p - 4 >= CS and is_uncond_jump(w(p - 4))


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
    return {struct.unpack_from('<I', blob, off + i * 4)[0] for i in range(max(0, n) // 4)}


cand = set()
cand |= scan_code(main, MO, MV, CE - MV)
cand |= scan_data(main, MO + CE - MV, len(main) - MO - (CE - MV))
for path in sys.argv[3:]:
    ov = open(path, 'rb').read()
    magic, oid, la, tsz, dsz, bsz, c0, c1 = struct.unpack_from('<4sI6I', ov, 0)
    cand |= scan_code(ov, 0x40, la + 0x40, tsz)
    cand |= scan_data(ov, 0x40 + tsz, dsz)

entries = set()
files = list(runner.glob('sub_*.cpp')) + list(runner.glob('zz_ovl_ZMAIN_*.cpp'))
for f in files:
    m = re.search(r'sub_([0-9A-F]{8})_', f.name)
    if m:
        entries.add(int(m.group(1), 16))
    t = f.read_text(errors='replace')
    entries.update(int(c, 16) for c in re.findall(r'case 0x([0-9a-fA-F]+)u:', t))
    entries.update(int(c, 16) for c in re.findall(r'\bentry_[0-9a-f]+_0x([0-9a-f]+)\b', t))

missing = sorted(a for a in cand if CS <= a < CE and a % 4 == 0 and a not in entries and after_jump(a))
print(f'main code {CS:#x}-{CE:#x}: {len(files)} files, {len(entries)} entries, '
      f'{len(missing)} pointed-at addresses after a jump with no entry')
for a in missing:
    p = a - 4
    while w(p) == 0:
        p -= 4
    print(f'  {a:#x}  (prev non-zero {p:#x}: {w(p):08x}, before {w(p - 4):08x})')
