"""Makes the C++ of the game from the program files of your own disc 1, ready to compile.

  py make_game.py --recomp ps2_recomp.exe --disc <folder with SLUS_210.41, OPENING.BIN, FIELD.BIN, BATTLE.BIN>
                  --config <config folder> --out <folder>

Steps: ELF files, five runs of PS2Recomp, banks for the overlays, the changes of changes.py, the hot functions a second
time (hotgen.py), units.json (which files are compiled together and how), and a check that every address in the function
tables has its entry. The folder holds nothing else afterwards; files that stay the same are not written again.
The result is made from the game: never pass it on.
"""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
import tomllib
from pathlib import Path

import banks
import changes
import entrycheck
import hotgen
import prepare_elf

HERE = Path(__file__).resolve().parent
SOURCES = {'main': 'SLUS_210.41', 'OPENING': 'OPENING.BIN', 'FIELD': 'FIELD.BIN', 'BATTLE': 'BATTLE.BIN'}
BIG = 1_000_000       # bytes; the compiler runs out of memory on such a function with optimisation
PER_UNIT = 8          # files that are compiled together
# A small function that stands in the bank file of BATTLE. With a file of its own all units after it would hold other
# files than the ones that are known to compile with 8 GB of memory.
IN_BANK = {'entry_6e7c80_0x6e7f00.cpp'}


class Stop(Exception):
    pass


def recompile(exe, work, name, config, data, more_entries=()):
    """Runs PS2Recomp in work and returns the folder with its output."""
    program = name.split('+')[0]
    base, memory = prepare_elf.memory(program, data)
    run = name.replace('+', '_')
    (work / f'{run}.elf').write_bytes(prepare_elf.main_elf(data) if program == 'main' else prepare_elf.overlay_elf(data))
    text = lambda values: '[' + ', '.join(f'"{v}"' for v in values) + ']'
    lines = ['[general]', f'input = "{run}.elf"', f'output = "./{run}/"', 'ghidra_output = ""', 'single_file_output = false',
             'patch_syscalls = false', 'patch_cop0 = true', 'patch_cache = true', 'skip = []',
             f'stubs = {text(config["stubs"])}', f'entry_points = {text([*config["entry_points"], *more_entries])}']
    if config.get('mmio'):
        lines += ['[mmio]'] + [f'"{int(a, 0):#x}" = "{r:#x}"' for a, r in config['mmio'].items()]
    for address, count in config['jump_tables'].items():
        at = int(address, 0) - base
        targets = [int.from_bytes(memory[at + 4 * i:at + 4 * i + 4], 'little') for i in range(count)]
        lines += ['[[jump_tables.table]]', f'address = "{address}"',
                  'entries = [' + ', '.join(f'{{ index = {i}, target = "{t:#x}" }}' for i, t in enumerate(targets)) + ']']
    (work / f'{run}.toml').write_text('\n'.join(lines) + '\n', encoding='ascii')
    (work / run).mkdir()
    with open(work / f'{run}.log', 'wb') as log:
        code = subprocess.run([str(exe), f'{run}.toml'], cwd=work, stdin=subprocess.DEVNULL, stdout=log, stderr=log).returncode
    if code or not (work / run / 'register_functions.cpp').exists():
        raise Stop(f'the recompiler failed on {SOURCES[program]} (exit code {code}), see {work / (run + ".log")}')
    (work / f'{run}.elf').unlink()
    return work / run


def make_units(names, size, without_inline):
    """The compile units: sorted by name, PER_UNIT files each, big files alone."""
    hot = sorted(n for n in names if re.fullmatch(r'hot_\d+\.cpp', n))
    alone = [n for n in names if n not in hot and (size[n] > BIG or n == 'register_functions.cpp')]
    rest = sorted(set(names) - set(hot) - set(alone))
    units = []
    for i in range(0, len(rest), PER_UNIT):
        files = rest[i:i + PER_UNIT]
        units.append({'name': f'unity_{i // PER_UNIT}', 'kind': 'nolog' if without_inline & set(files) else 'inline', 'files': files})
    units += [{'name': n[:-4], 'kind': 'big', 'files': [n]} for n in sorted(alone)]
    return units + [{'name': n[:-4], 'kind': 'hot', 'files': [n]} for n in hot]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--recomp', required=True, type=Path, help='ps2_recomp.exe (PS2Recomp e563698 with patches/ps2recomp-e563698.patch)')
    ap.add_argument('--disc', required=True, type=Path, help='folder with the files of disc 1')
    ap.add_argument('--config', required=True, type=Path, help='config folder of the repository')
    ap.add_argument('--out', required=True, type=Path, help='folder for the result; other .cpp and .h files in it are deleted')
    ap.add_argument('--keep-work', action='store_true', help='keep the folder <out>.work with the output of the recompiler')
    a = ap.parse_args()
    start = time.time()
    say = lambda text: print(f'[{time.time() - start:5.0f} s] {text}', flush=True)
    recomp, out = a.recomp.resolve(), a.out.resolve()
    if not recomp.is_file():
        raise Stop(f'no recompiler at {recomp}')

    data = {}
    sums = json.loads((a.config / 'disc1.json').read_text(encoding='utf-8'))
    for name, file in SOURCES.items():
        p = a.disc / file
        if not p.is_file():
            raise Stop(f'{file} is not in {a.disc}')
        data[name] = p.read_bytes()
        if hashlib.sha256(data[name]).hexdigest() != sums[file][1]:
            raise Stop(f'{p} is not the file of the USA version of disc 1 (its checksum differs)')
    load = lambda name: tomllib.loads((a.config / f'{name}.toml').read_text(encoding='utf-8'))
    config = {name: load(name) for name in SOURCES}

    work = out.with_name(out.name + '.work')
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    out.mkdir(exist_ok=True)
    (out / 'units.json').unlink(missing_ok=True)
    size = {}  # every file of the result

    def read_from(folder):
        return lambda n: (folder / n).read_bytes().replace(b'\r\n', b'\n').decode('latin-1')

    read = read_from(out)

    def put(name, text):
        if name in size:
            raise Stop(f'{name} was made twice')
        if name in changes.CHANGES:
            text = changes.apply(name, text)
        new = text.encode('latin-1')
        size[name] = len(new)
        p = out / name
        if not p.exists() or p.stat().st_size != len(new) or p.read_bytes() != new:
            p.write_bytes(new)

    sources = lambda folder: sorted(p.name for p in folder.glob('*.cpp') if p.name != 'register_functions.cpp')

    # the main program
    normal = recompile(recomp, work, 'main', config['main'], data['main'])
    get, digest = read_from(normal), {}
    for n in sources(normal):
        text = get(n)
        digest[n] = hashlib.sha256(text.encode('latin-1')).digest()
        put(n, text)
    for n in ('register_functions.cpp', 'ps2_recompiled_functions.h', 'ps2_recompiled_stubs.h'):
        put(n, get(n))
    if not a.keep_work:
        shutil.rmtree(normal)
    say(f'main program: {len(digest)} functions')

    # the main program once more with entries for the overlays: only the functions that differ
    extra = recompile(recomp, work, 'main+entries', config['main'], data['main'], load('main_entries')['entry_points'])
    get = read_from(extra)
    differ = [n for n in sources(extra) if hashlib.sha256(get(n).encode('latin-1')).digest() != digest.get(n)]
    banks.make_bank('ZMAIN', None, differ, get('ps2_recompiled_functions.h'), get('register_functions.cpp'), get, put)
    if not a.keep_work:
        shutil.rmtree(extra)
    say(f'entries for the overlays: {len(differ)} functions')

    for name in ('OPENING', 'FIELD', 'BATTLE'):
        folder = recompile(recomp, work, name, config[name], data[name])
        get, files = read_from(folder), sources(folder)
        header = prepare_elf.overlay_header(data[name])[:2]
        banks.make_bank(name, header, files, get('ps2_recompiled_functions.h'), get('register_functions.cpp'), get, put, IN_BANK)
        if not a.keep_work:
            shutil.rmtree(folder)
        say(f'{name}: {len(files)} functions')

    lost = set(changes.CHANGES) - set(size)
    if lost:
        raise Stop(f'changes.py names functions that were not made: {" ".join(sorted(lost))}')
    put('game_changes.h', (HERE / 'game_changes.h').read_text(encoding='ascii'))

    hot = hotgen.read_list((a.config / 'hot_functions.txt').read_text(encoding='ascii'))
    twice = set(hot) & set(changes.CHANGES)
    if twice:
        raise Stop(f'changed functions cannot be hot functions: {" ".join(sorted(twice))}')
    texts, refused = hotgen.make_units(hot, read)
    for n, text in texts.items():
        put(n, text)
    say(f'hot functions: {len(hot) - len(refused)} written again, {len(refused)} left as they are')

    lines = (a.config / 'large_units.txt').read_text(encoding='ascii').splitlines()
    without_inline = {x for x in lines if x and x[0] != '#'}
    names = [n for n in size if n.endswith('.cpp')]
    if without_inline - set(names):
        raise Stop(f'large_units.txt names files that were not made: {" ".join(sorted(without_inline - set(names)))}')
    units = make_units(names, size, without_inline)
    for p in [*out.glob('*.cpp'), *out.glob('*.h')]:
        if p.name not in size:
            p.unlink()

    checked, bad = entrycheck.check(names, read)
    if bad:
        raise Stop(f'{len(bad)} functions lack entries that the function tables lead to, first: {bad[0]}')
    (out / 'units.json').write_text(json.dumps({'version': 1, 'units': units}, indent=0) + '\n', encoding='ascii', newline='\n')
    if not a.keep_work:
        shutil.rmtree(work)
    say(f'{checked} entries checked; {len(size)} files, {sum(size.values()) / 1e6:.0f} MB, {len(units)} units in {out}')


if __name__ == '__main__':
    try:
        main()
    except (Stop, ValueError, OSError, KeyError) as e:
        print(f'make_game.py: {str(e) if not isinstance(e, KeyError) else "missing in the configuration: " + str(e)}', file=sys.stderr)
        raise SystemExit(1)
