"""Builds the test programs and special versions of the game from what build.py has compiled. Results: out/test/bin/.

  py tools/dev/testbuild.py replay                               draws F9 captures again without the game (picture/check.py uses it)
  py tools/dev/testbuild.py replay --src ..\\shc-old --name old   the same with the drawing code of another checkout: replay-old.exe
  py tools/dev/testbuild.py recplay                              plays recordings of the drawing (picture/recorder.py)
  py tools/dev/testbuild.py vu1                                  VU1 programs against the interpreter (vu1/check.py uses it)
  py tools/dev/testbuild.py iop                                  sound driver against the interpreter (iop/check.py uses it)
  py tools/dev/testbuild.py game --name record --record          the game with the recorder in it: SHC-record.exe
  py tools/dev/testbuild.py game --name ab --define LEAN_AB      the game with a switch that compare.py --switch turns
  py tools/dev/testbuild.py game --name count --count            the game that counts for the compiler profile (profile/profile.py)
  py tools/dev/testbuild.py game --name asan --asan              the game that stops at the first wrong use of memory (slow)
  py tools/dev/testbuild.py game --name x --src ..\\shc-old       this game with the drawing code of another checkout

Run build.py first; only the changed files are compiled here. Linking a game takes a few minutes and up to 3 GB of memory."""
import hashlib
import re
import shutil
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import common as c

build = c.build
BIN = c.TEST / 'bin'
DRAWING = ['lib/gs/gs_frontend', 'lib/gs/gs_cpu_backend', 'lib/gs/ps2_gs_memory', 'lib/gs/vulkan/gpu_replay']
VU1 = ['lib/vu/ps2_vu1_core', 'vu1/vu1_programs', 'lib/vu/ps2_vu1_upper', 'lib/vu/ps2_vu1_lower', 'lib/ps2_memory', 'lib/ps2_vif1_interpreter', 'lib/gs/ps2_gif_arbiter']


def plan():
    """(units by name, the linker's list, libraries) of build.py"""
    here = build.os.getcwd()
    build.os.chdir(c.ROOT)
    try:
        units, link, libs = build.load_plan()
    finally:
        build.os.chdir(here)
    return {u.name: u for u in units}, link, libs


def contents(folder):
    """One number for all files of a folder, also of another checkout."""
    h = hashlib.sha256()
    for f in sorted(folder.rglob('*')):
        if f.suffix in ('.cpp', '.h', '.inc', '.hpp'):
            h.update(f.relative_to(folder).as_posix().encode() + b'\0' + f.read_bytes())
    return h.hexdigest()


def compile_as(o, unit, to, src=None, text=None, add=(), drop=()):
    """Compiles a unit of build.py into out/test/obj/<to>/: from another checkout (src), with changed text, more or fewer options."""
    source = Path(unit.sources[0])
    folder = (Path(src) if src else c.ROOT) / source.parent
    flags = [f for f in unit.flags if f not in drop]
    if src:
        flags = [f'/I{Path(src).as_posix()}/{f[2:]}' if f.startswith('/Isrc/') else f for f in flags]
        text = text if text is not None else (folder / source.name).read_text(encoding='utf-8')
    obj = c.TEST / 'obj' / to / (source.stem + '.obj')
    obj.parent.mkdir(parents=True, exist_ok=True)
    file = folder / source.name
    if text is not None:
        file = obj.with_suffix('.cpp')
        file.write_text(text, encoding='utf-8', newline='\n')
        flags = flags + [f'/I{folder.as_posix()}']
    key = build.digest([flags, list(add), hashlib.sha256(file.read_bytes()).hexdigest(), contents(folder), contents((Path(src) if src else c.ROOT) / 'src/ps2xRuntime/include')])
    mark = obj.with_suffix('.key')
    if obj.exists() and mark.exists() and mark.read_text() == key:
        return obj
    print(f'compiling {source.name} ({to})', flush=True)
    obj.unlink(missing_ok=True)
    c.compiler(['cl', *flags, *add, '/c', f'/Fo{obj}', str(file)], f'Compiling {source.name}', o)
    mark.write_text(key)
    return obj


def own(o, units, name):
    """The object build.py made."""
    u = units[name]
    if not (c.ROOT / u.obj).exists():
        raise c.Stop(f'{u.obj} is missing. Run build.py first (or: py build.py --only compile --objects "{name.rsplit("/", 1)[-1]}").')
    if not build.up_to_date(u, build.compiler_id(o)):
        print(f'NOTE: {u.obj} is older than its source; run build.py to use the new one.', flush=True)
    return c.ROOT / u.obj


def libraries(o, link, libs):
    """All libraries of the game. Those build.py makes while linking are made here if that has not happened yet."""
    out = []
    for l in link:
        if not l.endswith('.lib'):
            continue
        name = Path(l).stem
        if name in libs and l.startswith('out/link/') and not (c.ROOT / l).exists():
            to, members = c.TEST / f'lib/{name}.lib', libs[name]
            if not to.exists():
                to.parent.mkdir(parents=True, exist_ok=True)
                c.compiler(['lib', '/NOLOGO', '/MACHINE:X64', f'/OUT:{to}', *([f'/DEF:{members}'] if isinstance(members, str) else members)], f'Library {name}', o)
            l = str(to)
        out.append(l)
    return out


def drawing(o, units, name):
    """The objects of the drawing code: build.py's own, or compiled from another checkout, with the recorder or with switches."""
    if not (o.src or o.define or o.record):
        return [own(o, units, n) for n in DRAWING]
    out = []
    for n in DRAWING:
        text = None
        if o.record and n.endswith('gs_frontend'):
            sys.path.insert(0, str(c.DEV / 'picture'))
            import recorder
            try:
                text = recorder.patch(((Path(o.src) if o.src else c.ROOT) / units[n].sources[0]).read_text(encoding='utf-8'))
            except ValueError as e:
                raise c.Stop(str(e))
        changed = o.src or text is not None or (o.define and ('gs_frontend' in n or 'gs_cpu_backend' in n))
        out.append(compile_as(o, units[n], name, o.src, text, [f'/D{d}' for d in o.define]) if changed else own(o, units, n))
    return out


def link_to(o, exe, items, more=()):
    exe.parent.mkdir(parents=True, exist_ok=True)
    if exe.exists():
        try:
            exe.unlink()
        except PermissionError:
            raise c.Stop(f'{exe} is still running.')
    print(f'linking {exe.name}', flush=True)
    t = time.time()
    c.compiler(['link', '/NOLOGO', '/LTCG', '/FORCE:MULTIPLE', '/STACK:33554432', '/MACHINE:X64', '/IGNORE:4006,4088,4099', f'/OUT:{exe}',
                f'/MAP:{exe.with_suffix(".map")}', *more, *items], f'Linking {exe.name}', o)
    shutil.copy(c.TEST / 'compiler.log', exe.with_suffix('.link.log'))
    for f in (c.ROOT / build.PLACES['ffmpeg'] / 'bin').glob('*.dll'):  # the libraries of the game refer to them
        if not (BIN / f.name).exists():
            shutil.copy(f, BIN / f.name)
    print(f'{exe} ({exe.stat().st_size >> 20} MB, {time.time() - t:.0f} s)')


def program(o, main_file, exe, units, link, libs, objects, group='runtime', add=()):
    """A small test program: one source of tools/dev and objects of the game."""
    main_file = c.DEV / main_file
    obj = c.TEST / 'obj' / exe.stem / (main_file.stem + '.obj')
    obj.parent.mkdir(parents=True, exist_ok=True)
    flags = [f for f in units['lib/ps2_memory'].flags]
    if o.src:
        flags = [f'/I{Path(o.src).as_posix()}/{f[2:]}' if f.startswith('/Isrc/') else f for f in flags]
    print(f'compiling {main_file.name}', flush=True)
    c.compiler(['cl', *flags, '/arch:AVX2', *add, '/c', f'/Fo{obj}', str(main_file)], f'Compiling {main_file.name}', o)
    link_to(o, exe, [obj, *objects, *libraries(o, link, libs), 'dbghelp.lib'], ['/SUBSYSTEM:CONSOLE'])


def vc_file(o, name):
    """A DLL of Visual Studio beside its compiler."""
    f = Path(build.tool(o, 'cl')).parent / name
    if not f.exists():
        raise c.Stop(f'{f} is missing. Install the part of Visual Studio for it (Visual Studio Installer, "C++ AddressSanitizer" or "C++ profile guided optimization").')
    shutil.copy(f, BIN / name)


def game(o, units, link, libs):
    if not o.name:
        raise c.Stop('--name is needed: the result is out/test/bin/SHC-<name>.exe')
    swap, more, extra = {}, ['/MANIFEST:EMBED', '/SUBSYSTEM:CONSOLE'], []
    for n, obj in zip(DRAWING, drawing(o, units, 'game-' + o.name)):
        swap[units[n].obj] = str(obj)
    if o.asan:
        for u in units.values():
            if u.obj in link and u.sources[0].startswith('src/') and not u.pch and not u.name.startswith('runner_support/'):
                swap[u.obj] = str(compile_as(o, u, 'game-' + o.name + '/' + u.name.replace('/', '-'), o.src if u.name in DRAWING else None, None,
                                             ['/fsanitize=address', '/Zi', '/D_DISABLE_VECTOR_ANNOTATION', '/D_DISABLE_STRING_ANNOTATION', f'/Fd{c.TEST / "obj" / "asan.pdb"}', '/FS'], ('/GL', '/GS')))
        more += ['/DEBUG', '/INCREMENTAL:NO']
    items = [swap.get(l, l) for l in link if not l.endswith('.lib')]
    missing = [l for l in items if not (c.ROOT / l).exists()]
    if missing:
        raise c.Stop(f'{len(missing)} objects are missing, for example {missing[0]}. Run build.py first.')
    if o.count:
        flags = units['lib/ps2_memory'].flags
        hook = c.TEST / 'obj/replay_hook.obj'
        c.compiler(['cl', *flags, '/c', f'/Fo{hook}', str(c.DEV / 'profile/replay_hook.cpp')], 'Compiling replay_hook.cpp', o)
        pgd = c.TEST / 'profile/count.pgd'
        pgd.parent.mkdir(parents=True, exist_ok=True)
        extra, more = [hook], more + ['/GENPROFILE:NOEXACT', f'/PGD:{pgd}']
    elif o.profile:
        copy = c.TEST / 'profile' / f'use-{o.name}.pgd'  # the linker writes into it
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(o.profile, copy)
        more += ['/USEPROFILE', f'/PGD:{copy}']
    keep = libraries(o, link, libs)
    link_to(o, BIN / f'SHC-{o.name}.exe', [*items, *extra, *keep], more)
    if o.count:
        vc_file(o, 'pgort140.dll')
        shutil.copy(c.TEST / 'profile/count.pgd', c.TEST / 'profile/empty.pgd')  # untouched copy: counts are merged into copies of it
    if o.asan:
        vc_file(o, 'clang_rt.asan_dynamic-x86_64.dll')
    for l in (BIN / f'SHC-{o.name}.link.log').read_text(errors='replace').splitlines():
        if re.search(r'profile data|PG\d{4}', l):
            print('  ', l[:200])


def main():
    p = c.parser(__doc__)
    p.add_argument('what', choices=('replay', 'recplay', 'vu1', 'iop', 'game'))
    p.add_argument('--src', metavar='CHECKOUT', help='take the drawing code from this checkout')
    p.add_argument('--name', help='<what>-<name>.exe, to keep several versions')
    p.add_argument('--define', action='append', default=[], metavar='X', help='compile the drawing code with /DX')
    p.add_argument('--record', action='store_true', help='with the recorder')
    p.add_argument('--count', action='store_true', help='game: count for the compiler profile')
    p.add_argument('--profile', metavar='PGD', help='game: use a compiler profile')
    p.add_argument('--asan', action='store_true', help='game: with AddressSanitizer')
    p.add_argument('--vs', help='folder of Visual Studio 2022')
    o = p.parse_args()
    if o.src:
        o.src = str(Path(o.src).resolve())
        if not (Path(o.src) / 'src/ps2xRuntime/include').is_dir():
            raise c.Stop(f'{o.src} is not a checkout of this repository')
    BIN.mkdir(parents=True, exist_ok=True)
    units, link, libs = plan()
    exe = BIN / f'{o.what}{"-" + o.name if o.name else ""}.exe'
    if o.what in ('replay', 'recplay'):
        program(o, f'picture/{o.what}.cpp', exe, units, link, libs, drawing(o, units, exe.stem), add=['/DREC_TEST'] if o.record and o.what == 'recplay' else [])
    elif o.what == 'vu1':
        for n in ('replay', 'scan'):
            program(o, f'vu1/{n}.cpp', BIN / f'vu1-{n}{"-" + o.name if o.name else ""}.exe', units, link, libs, [own(o, units, u) for u in VU1 + DRAWING])
    elif o.what == 'iop':
        inside = [u for u in units.values() if u.name.startswith('emulator/') or u.name in ('ps2_path', 'iop/iop_programs')]
        obj = c.TEST / 'obj/iop-test.obj'
        obj.parent.mkdir(parents=True, exist_ok=True)
        c.compiler(['cl', *units['emulator/iop_emulator'].flags, '/c', f'/Fo{obj}', str(c.DEV / 'iop/test.cpp')], 'Compiling iop/test.cpp', o)
        link_to(o, exe, [obj] + [own(o, units, u.name) for u in inside if u.name != 'emulator/iop_emulator'], ['/SUBSYSTEM:CONSOLE'])
    else:
        game(o, units, link, libs)


if __name__ == '__main__':
    c.main(main)
