"""Turns the program files of the disc into ELF files that PS2Recomp can read, with code and data in sections of their own.

main_elf(data)     SLUS_210.41: one unnamed section with code and data in it. The new file has named sections at the
                   limits below; the program headers and so the loaded memory stay the same.
overlay_elf(data)  OPENING/FIELD/BATTLE.BIN ("MWo3" overlays): the game loads the whole file, header included, at the
                   address in the header; the code starts 0x40 bytes after it.
"""
import struct

CODE, DATA = (1, 6), (1, 3)  # (type, flags) of a section
BASE, FILE_START, FILE_SIZE, MEM_SIZE = 0x200000, 0x100, 0x23FC00, 0x25EA80
REGINFO, REGINFO_SIZE = 0x23FD58, 0x18
LAYOUT = [
    ('.text', 0x200000, 0x416F80, CODE),
    ('.data', 0x416F80, 0x437300, DATA),
    ('.text.init', 0x437300, 0x437E80, CODE),  # static constructors, in the middle of the data
    ('.data2', 0x437E80, BASE + FILE_SIZE, DATA),
]


def section(name, kind, flags, address, offset, size, align):
    return struct.pack('<10I', name, kind, flags, address, offset, size, 0, 0, align, 0)


def main_elf(d):
    phoff, phnum = struct.unpack_from('<I', d, 28)[0], struct.unpack_from('<H', d, 44)[0]
    body, reginfo = d[FILE_START:FILE_START + FILE_SIZE], d[REGINFO:REGINFO + REGINFO_SIZE]
    strings, at = b'\0', {}
    for n in [x[0] for x in LAYOUT] + ['.bss', '.shstrtab', '.reginfo']:
        at[n] = len(strings)
        strings += n.encode() + b'\0'
    off_body = 0x100
    off_reg = off_body + FILE_SIZE
    off_str = off_reg + len(reginfo)
    off_sec = (off_str + len(strings) + 3) & ~3
    s = section(0, 0, 0, 0, 0, 0, 0)
    for n, a, e, (kind, flags) in LAYOUT:
        s += section(at[n], kind, flags, a, off_body + a - BASE, e - a, 16)
    s += section(at['.bss'], 8, 3, BASE + FILE_SIZE, off_body + FILE_SIZE, MEM_SIZE - FILE_SIZE, 16)
    s += section(at['.shstrtab'], 3, 0, 0, off_str, len(strings), 1)
    s += section(at['.reginfo'], 0x70000006, 2, 0, off_reg, len(reginfo), 4)
    head = bytearray(d[:52])
    struct.pack_into('<II', head, 28, 52, off_sec)
    count = len(LAYOUT) + 4
    struct.pack_into('<HHH', head, 46, 40, count, count - 2)
    out = bytes(head) + d[phoff:phoff + 32 * phnum]
    out += b'\0' * (off_body - len(out)) + body + reginfo + strings
    return out + b'\0' * (off_sec - len(out)) + s


def overlay_header(d):
    magic, number, load, text, data, bss, ctors, ctors_end = struct.unpack_from('<4s7I', d, 0)
    if magic != b'MWo3':
        raise ValueError('no MWo3 overlay')
    return number, load, text, data, bss, ctors, ctors_end


def overlay_elf(d):
    _, load, text, data, bss, c0, c1 = overlay_header(d)
    H, off_body = 0x40, 0x100
    body = d[:H + text + data]
    strings = b'\0.text\0.data\0.bss\0.shstrtab\0.ovlhdr\0.text.init\0'
    name = lambda n: strings.index(b'\0' + n + b'\0') + 1
    off_str = off_body + len(body)
    off_sec = (off_str + len(strings) + 3) & ~3
    offset = lambda a: off_body + a - load
    start, end = load + H + text, load + H + text + data  # of the data
    s = section(0, 0, 0, 0, 0, 0, 0) + section(name(b'.text'), *CODE, load + H, off_body + H, text, 64)
    if c1 > c0:  # the static constructors lie in the data, right before the table of their addresses
        first = min(struct.unpack_from(f'<{(c1 - c0) // 4}I', d, c0 - load))
        s += section(name(b'.data'), *DATA, start, offset(start), first - start, 16)
        s += section(name(b'.text.init'), *CODE, first, offset(first), c0 - first, 16)
        s += section(name(b'.data'), *DATA, c0, offset(c0), end - c0, 16)
    else:
        s += section(name(b'.data'), *DATA, start, offset(start), data, 16)
    s += section(name(b'.bss'), 8, 3, end, offset(end), bss, 16)
    s += section(name(b'.shstrtab'), 3, 0, 0, off_str, len(strings), 1)
    s += section(name(b'.ovlhdr'), 1, 2, load, off_body, H, 16)
    count = len(s) // 40
    out = b'\x7fELF\x01\x01\x01' + b'\0' * 9
    out += struct.pack('<HHIIIIIHHHHHH', 2, 8, 1, load + H, 52, off_sec, 0x20924000, 52, 32, 1, 40, count, count - 2)
    out += struct.pack('<8I', 1, off_body, load, load, len(body), len(body) + bss, 7, 0x40)
    out += b'\0' * (off_body - len(out)) + body + strings
    return out + b'\0' * (off_sec - len(out)) + s


def memory(name, d):
    """(address, bytes) of a program file as it lies in the memory of the PS2."""
    if name == 'main':
        return BASE, d[FILE_START:FILE_START + FILE_SIZE]
    return overlay_header(d)[1], d
