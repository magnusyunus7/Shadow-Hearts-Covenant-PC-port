"""Every address in the function tables needs an entry (a case) in the function it leads to, or the game stops there."""
import re


def check(names, read):
    """names: files of the game folder; read(name) -> text. Returns (checked, list of 'function: addresses')."""
    names = set(names)
    want = {}  # file -> addresses

    def first(function):  # sub_<start>_0x<start> or entry_<start>_0x<end>
        return int(function.split('_')[1], 16)

    def look(prefix, function, address):
        if address != first(function):
            want.setdefault(f'{prefix}{function}.cpp', set()).add(address)

    for bank in sorted(n for n in names if re.fullmatch(r'zz_ovl_\w+?_bank\.cpp', n)):
        s = read(bank)
        base = int(re.search(r'tableBase = 0x([0-9A-Fa-f]+)', s)[1], 16)
        functions = re.findall(r'^    (\w+_0x[0-9a-f]+),$', s, re.M)
        for a, n, f in re.findall(r'\{(\d+)u, (\d+)u, (\d+)u\}', s):
            f = functions[int(f)]
            prefix = bank[:-len('bank.cpp')]
            for k in range(int(n)):
                address = base + 4 * (int(a) + k)
                if prefix + f + '.cpp' in names:
                    look(prefix, f, address)
                elif address != first(f):  # stands in the bank file
                    want.setdefault(bank, set()).add(address)
    for f, a in re.findall(r'\] = (\w+_0x[0-9a-f]+); // 0x([0-9a-f]+)', read('register_functions.cpp')):
        look('', f, int(a, 16))
    bad = []
    for n, addresses in sorted(want.items()):
        if n not in names:
            bad.append(f'{n}: no such file')
            continue
        lost = addresses - {int(x, 16) for x in re.findall(r'case 0x([0-9a-fA-F]+)u?:', read(n))}
        if lost:
            bad.append(f'{n}: ' + ' '.join(f'0x{x:x}' for x in sorted(lost)[:8]))
    return sum(map(len, want.values())), bad
