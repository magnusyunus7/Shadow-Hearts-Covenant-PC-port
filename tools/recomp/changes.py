"""Fixes in the translated game code, described by function and instruction address.

A change replaces one part of the C++ that PS2Recomp wrote for one instruction, or puts hand-written lines before it:
    value    what the instruction puts into its register
    compare  the second number of a float comparison
    cycles   the processor cycles that a jump back counts
    before   lines that run before the instruction, also when it is jumped to
    start    lines at the start of the function (address 0)
Every place has the SHA-256 (first 16 digits) of the code it expects there; anything else stops the build.
The helpers are in game_changes.h.
"""
import hashlib
import re

# A resumed function still has the address of the effect in the saved register s3 (19).
ENTRY_SIZE = '''\
    const auto entrySize = [&](uint32_t index) {
        const uint32_t base = READ32(ADD32(GPR_U32(ctx, 19), 4));
        return READ16(base + index * shc_changes::kEntryBytes + shc_changes::kPacketSizeOffset);
    };
    uint32_t activeCount = UINT32_MAX;
    const auto entryCount = [&] {
        if (activeCount == UINT32_MAX)
            activeCount = shc_changes::activeEntryCount(READ32(ADD32(GPR_U32(ctx, 19), 8)), entrySize);
        return activeCount;
    };
'''
SKIP_EMPTY = '''\
    if (entrySize(GPR_U32(ctx, 18)) == 0) {
        goto label_31fcc8;
    }
'''
CAPTURE = '''\
    if (READ32(ADD32(GPR_U32(ctx, 29), 128u)) == 0x3e5b6cu)
        shc_shatter::captureField(runtime, GPR_U32(ctx, 21));
'''

CHANGES = {
    # Blessed light: entries without a packet are left out, and the last one with a packet ends the transfer.
    'sub_0031E940_0x31e940.cpp': [
        (0, 'start', ENTRY_SIZE, 'd7a06b9b07be6c11'),
        (0x31e998, 'value', '(int32_t)entryCount()', '28e1f9516ddadb8e'),
        (0x31ecf8, 'value', '(int32_t)entryCount()', '6945d91092fca8bc'),
        (0x31ed7c, 'value', '(int32_t)entryCount()', '238a409d298a4106'),
        (0x31ed98, 'before', SKIP_EMPTY, 'a0d359ce625743a2'),
        (0x31f1a8, 'value', '(int32_t)entryCount()', 'bf2871e381005bf5'),
        (0x31f928, 'value', '(int32_t)entryCount()', '2b5db75e71d7b44c'),
        (0x31fcd0, 'value', '(int32_t)entryCount()', '77667444d2b5999e'),
    ],
    # Blessed light, size of the packets: 7/12 instead of 1/3 (0x3F155556 as a float), for the larger window above.
    'sub_00320730_0x320730.cpp': [
        (0x3207a0, 'value', '(int32_t)((uint32_t)16149 << 16)', '85774d7c04e488f7'),
        (0x3207a4, 'value', 'GPR_U64(ctx, 2) | (uint64_t)(uint16_t)21846', '53ef93a3cb817653'),
    ],
    # Change to a battle: keep the picture of the field that the game chose for the shatter effect.
    'sub_003E9730_0x3e9730.cpp': [(0x3e97fc, 'before', CAPTURE, 'b6603ca9f87897e5')],
    # Main loop: the wait for the picture change passes in fewer rounds.
    'sub_00409CC0_0x409cc0.cpp': [(0x40a2e4, 'cycles', 'shc_changes::waitCycles()', '638c20195d4bd88a')],
    # Point in floor triangle: small tolerance at the edges (Yuri was sent back at the entrance of the Graveyard).
    'zz_ovl_FIELD_sub_00505850_0x505850.cpp': [
        (0x505a08, 'compare', 'shc_changes::seamLimit()', 'a59fc076dc559edb'),
        (0x505ac8, 'compare', 'shc_changes::seamLimit()', '3a71a4396d8aabf6'),
        (0x505b88, 'compare', 'shc_changes::seamLimit()', '66d3e6b2cad4a505'),
    ],
}
SWITCH = '    switch (ctx->pc) {\n'


def arguments(text, at):
    """[(start, end)] of the arguments of the call whose bracket opens at text[at]."""
    out, depth, start = [], 0, at + 1
    for i in range(at, len(text)):
        c = text[i]
        if c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
        if (c == ',' and depth == 1) or depth == 0:
            out.append((start, i))
            start = i + 1
            if depth == 0:
                return out
    raise ValueError('bracket')


def part(block, kind):
    """(start, end) of the text that a change of this kind replaces in the code of its instruction."""
    call, number, count = {'value': (r'SET_GPR_\w+\(', 2, 3), 'compare': (r'FPU_C_\w+\(', 1, 2), 'cycles': (r'eeCheckpointDue\(', 0, 1)}[kind]
    m, = re.finditer(call, block)
    a = arguments(block, m.end() - 1)
    if len(a) != count:
        raise ValueError('arguments')
    s, e = a[number]
    return s + len(block[s:e]) - len(block[s:e].lstrip()), e


def apply(name, text):
    for address, kind, new, expected in CHANGES[name]:
        where = f'{name}, 0x{address:x}'
        mark = SWITCH if kind == 'start' else f'    // 0x{address:x}: '
        if text.count('\n' + mark) != 1:
            raise ValueError(f'{where}: the instruction was not found once')
        at = text.index('\n' + mark) + 1
        end = at + len(mark) if kind == 'start' else re.compile(r'(?<=\n)(?:label_\w+:\n)*(?:    // 0x|\}\n)').search(text, at + len(mark)).start()
        block = text[at:end]
        found = hashlib.sha256(block.encode()).hexdigest()[:16]
        if found != expected:
            raise ValueError(f'{where}: the code differs from the expected one ({found} instead of {expected})')
        if kind in ('start', 'before'):
            block = new + ('\n' if kind == 'start' else '') + block
        else:
            s, e = part(block, kind)
            block = block[:s] + new + block[e:]
        text = text[:at] + block + text[end:]
    return '#include "game_changes.h"\n' + text
