"""Puts the folder for players together: launcher, game\\SHC.exe, DLLs, player guide, notices. Called by build.py.

An existing folder is brought up to date; saves, settings and logs in it stay. Microsoft's C++ runtime is left out (its licence does
not go together with the GPL; the launcher says when it is missing). Stops when anything that looks like disc data is in the
package, and for a zip also when a file holds the name of the user or his folder."""
import argparse, hashlib, os, re, shutil, sys, zipfile
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--exe', required=True, help='the linked game')
    p.add_argument('--launcher', required=True, help='SHC-Launcher.exe')
    p.add_argument('--dlls', required=True, help='folder with the FFmpeg DLLs')
    p.add_argument('--names', required=True, help='names of the DLLs that are needed, with commas, without .dll')
    p.add_argument('--licence', required=True, help='text of the GPL')
    p.add_argument('--out', required=True, help='the finished folder')
    p.add_argument('--zip', action='store_true', help='also write <out>.zip')
    a = p.parse_args()
    here, target = Path(__file__).resolve().parent, Path(a.out)
    files = {'SHC-Launcher.exe': Path(a.launcher), 'game/SHC.exe': Path(a.exe), 'LICENSE.txt': Path(a.licence)}
    files |= {n: here / n for n in ('README.txt', 'THIRD-PARTY-NOTICES.txt')}
    files |= {f'game/{n}.dll': Path(a.dlls) / f'{n}.dll' for n in a.names.split(',')}
    user = os.environ.get('USERNAME', '').lower()
    private = [w.encode(c) for w in (f'users\\{user}', f'users/{user}') for c in ('utf-8', 'utf-16le')] if user else []
    for name, source in files.items():
        if re.search(r'\.(iso|irx|pkb|bin|elf|pdb|map|pgd|ram|log|ini)$|SLUS|SYSTEM\.CNF|msvcp|vcruntime|concrt', name, re.I):
            sys.exit(f'must not be in the package: {name}')
        if not source.is_file():
            sys.exit(f'missing: {source}')
        if any(w in source.read_bytes().lower() for w in private):
            if a.zip:
                sys.exit(f'{source} holds the name of your user folder')
            print(f'note: {name} holds the name of your user folder')
    for name, source in files.items():
        to = target / name
        to.parent.mkdir(parents=True, exist_ok=True)
        try:
            shutil.copyfile(source, to)
        except PermissionError:
            sys.exit(f'{to} is in use. Close the game and the launcher and start the build again.')
    print(len(files), 'files,', sum((target / n).stat().st_size for n in files) >> 20, 'MB')
    if a.zip:
        z = target.with_name(target.name + '.zip')
        with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as out:
            for name in sorted(files):
                out.write(target / name, f'{target.name}/{name}')
        print('zip', z, z.stat().st_size >> 20, 'MB, SHA-256', hashlib.sha256(z.read_bytes()).hexdigest())


if __name__ == '__main__':
    main()
