# Developer guide

This folder holds what is known about the port, so that a person or an AI assistant with only a fresh clone can go on
with fixes. Written on 2026-12-31. The code is the final word: where a text here and the code differ, trust the code and
correct the text.

| File | Content |
|---|---|
| this file | map of the program, how a picture is made, how to change, build, test and release, where to start with a bug |
| [game.md](game.md) | what is known about the game itself: addresses, structures, quirks and where the fix for each sits |
| [performance.md](performance.md) | what limits the speed, what helped, what did not, how to measure |
| [switches.md](switches.md) | every `PS2X_*` environment switch |
| [pitfalls.md](pitfalls.md) | mistakes that cost time, and how to notice them |
| [private-files.md](private-files.md) | what can not be in the repository and must be kept elsewhere |

Never put into the repository: files from the discs, translated game code (`out/gen`), RAM or picture captures, and
listings of game or microcode. Addresses, sizes, hashes and descriptions are fine.

## The idea in short

The game's own code (MIPS R5900) is translated to C++ by PS2Recomp and compiled for the PC. Around it stands a
hand-written runtime which plays the part of the console: kernel, DMA, vector units, graphics chip, sound processor,
disc drive, pads and memory cards.

| Part of the PS2 | In the port |
|---|---|
| EE (main processor) | translated ahead of time: `out/gen/game`, made by `tools/recomp` |
| EE kernel, threads, interrupts, VBlank | `src/ps2xRuntime/src/lib/Kernel/EeScheduler.cpp`, `Kernel/Syscalls` |
| Sony libraries in the game | many are replaced by C++: `Kernel/Stubs` |
| VU1 (geometry) | 55 programs translated ahead of time (`out/gen/vu1`, made by `tools/vu1`), interpreter as fallback |
| VU0 | inline macros in the translated code (`ps2_runtime_macros.h`), `Kernel/Stubs/VU.cpp` |
| GS (graphics chip) | drawn by the processor on several threads; full-screen sprites also by an AMD graphics chip |
| IPU (videos) | `Kernel/Stubs/MPEG.cpp` with FFmpeg, and `src/ps2xRuntime/src/shc/scenevid.cpp` |
| IOP (sound and I/O processor) | interpreter with fast paths, plus the sound driver translated ahead of time (`tools/iop`) |
| SPU2 (sound chip) | `src/ps2xIOP/src/emulator/core/iop_spu2.h` |

## Which source file does what

`R` = `src/ps2xRuntime/src/lib`, `I` = `src/ps2xIOP/src/emulator`.

| File | Content |
|---|---|
| `src/ps2xRuntime/src/main.cpp` | program start, error box, last-chance error handlers |
| `R/ps2_runtime.cpp` | window and main loop, hot keys, calls between translated functions (dispatch), guest heap, battle attack recovery, Graveyard return fix, F9 capture |
| `R/ps2_memory.cpp` | hardware registers, DMA, EE timers, the VU1 worker thread (MTVU) and the GS front thread |
| `R/ps2_vif1_interpreter.cpp` | VIF1 commands: unpack, program start, direct packets |
| `R/vu/ps2_vu1_core.cpp` | VU1 interpreter, start of translated programs, VU1 helper threads |
| `R/vu/ps2_vu1_upper.cpp`, `ps2_vu1_lower.cpp` | single VU1 instructions |
| `vu1_aot_rt.h` | helpers used by the translated VU1 programs |
| `R/gs/gs_frontend.cpp` | GS registers, primitives, command queue, GS thread, drawing helpers and their order, picture snapshots |
| `R/gs/gs_cpu_backend.cpp` | the rasteriser: triangles, sprites, textures, uploads, conversion of the shown picture |
| `R/gs/vulkan/gpu_replay.cpp` | large sprites on an AMD graphics chip |
| `R/gs/ps2_gif_arbiter.cpp` | order of the three GIF paths |
| `R/Kernel/EeScheduler.cpp` | EE threads, events, VBlank clock, interrupts |
| `R/Kernel/Stubs/CD.cpp`, `R/discswap_win.cpp` | disc reads, disc change |
| `R/Kernel/Stubs/MemoryCard.cpp` | cards as folders, backups, repair of a save that was cut off |
| `R/Kernel/Stubs/GS.cpp` | `sceGs*` library calls, picture change (flip), screen copies |
| `R/Kernel/Stubs/LibC.cpp` | `printf` family, string and memory functions |
| `R/ps2_pad.cpp`, `R/pad_script.h` | controller and keyboard; button scripts for tests |
| `R/rumble_pad.cpp` | vibration (XInput and Sony pads) |
| `R/battle_assist.h`, `heap_index.h` | finds the actors of a battle in memory; index for the game's `malloc` |
| `R/live_probe.h` | look into and change the running game from a text file |
| `R/log_async.cpp` | log written on its own thread |
| `R/Kernel/HostProfiler.cpp` | sampling profiler, memory watch |
| `R/ps2_debug_panel.cpp` | F1 panel |
| `src/ps2xRuntime/src/shc/*.cpp` | fixes for this game only, one file per fault; [game.md](game.md) says which |
| `src/ps2xRuntime/src/runner_support/*` | headers and helpers the translated game code is compiled with |
| `I/iop_emulator.cpp`, `I/iop_run2.h` | IOP interpreter, fast paths, idle and loop skips, interrupt gate |
| `I/core/iop_spu2.h`, `audio_stretch.h` | sound chip and time stretch |
| `I/imports/*` | IOP system libraries (timers, disc, interrupts, files) |
| `I/iop_aot.h`, `iop_aot_rt.h` | link to the translated sound driver |
| `src/ps2xIOP/src/modules/*` | IOP modules done in C++: pads, sound library, memory card server |

The tools:

| File | Content |
|---|---|
| `build.py` | the whole build; `src/sources.json` lists files, compiler flags and link settings |
| `config/main.toml` | what PS2Recomp must know about the main program |
| `config/main_entries.toml` | more entry points of the main program (bank ZMAIN) |
| `config/FIELD.toml`, `BATTLE.toml`, `OPENING.toml` | entry points of the overlays |
| `config/hot_functions.txt` | functions that are translated a second time, faster |
| `config/large_units.txt` | functions so large that they are compiled without `inline.h` |
| `patches/ps2recomp-*.patch` | corrections of PS2Recomp itself |
| `tools/recomp/changes.py`, `game_changes.h` | fixes inside translated game functions, each checked by a hash |
| `tools/recomp/banks.py`, `entrycheck.py`, `hotgen.py` | overlay banks, entry check, faster translation |
| `tools/vu1/*`, `tools/iop/make_iop.py` | translators for VU1 programs and the sound driver |
| `tools/dev/` | everything to test, measure, record and debug; see the texts there |
| `release/` | launcher, player guide, package script, notices |

## The threads

| Thread | Work |
|---|---|
| main (window) | raylib loop, input, showing each new picture |
| `GameThread` | the game code, the IOP with the sound driver, mixing of the sound |
| `MTVUThread` | VIF1, VU1, sending GIF packets on |
| VU1 helpers (3) | some VU1 drawing programs, results put back in order |
| `GSFrontThread` | reads GIF packets, GS registers, builds draws |
| `GSWorker` | "GS thread": decides the order, gives work to the helpers, GPU sprites |
| `GSHelper` (up to 8) | drawing, uploads, copies, each for its own rows |
| upload pool | rows of large uploads |
| small ones | audio callback, log writer, vibration, disc watcher, freeing of memory |

`GameThread`, `MTVUThread`, `GSFrontThread` and the VU1 helpers have a higher priority when the processor has at least
8 logical cores (`PS2X_THREAD_PRIORITY`).

## How a picture goes through the program

1. The game builds a DMA chain in its memory and starts it. The chain is copied into the queue of the VU1 worker. The
   game may be two VBlank marks ahead of it (`PS2X_MTVU_AHEAD`).
2. The VU1 worker unpacks the data and runs the VU1 programs. They send GIF packets.
3. The GS front thread turns the packets into draws, uploads and register changes and puts them into a queue of blocks
   with 16 commands each.
4. The GS thread takes them out. Draws that do not touch each other go together as a run. Every drawing helper owns
   strips of 16 rows and draws only those. When a draw reads or writes memory pages that an unfinished draw writes, it
   waits (a fence). This order is the most delicate part of the program.
5. The game changes the shown buffer (flip) at a VBlank. The displayed pages are copied, converted and queued.
6. The window thread shows every new picture once, scaled to 4:3.

The game runs at up to 60 VBlanks per second. A slow scene runs slower; it is not caught up later
(`PS2X_VBLANK_MAX_DEBT`). The sound is stretched meanwhile.

## Change, build, test, release

### Set up

    git clone <this repository>
    py build.py --disc1 "D:\disc 1.iso" --disc2 "D:\disc 2.iso"

The first build takes some hours. Everything it makes is in `out/`. The next one compiles only what changed. A changed
header that everybody includes compiles nearly everything again.

### Find the right place for a change

| What you want to change | Where |
|---|---|
| the runtime | `src/ps2xRuntime`, `src/ps2xIOP`; then `py build.py` |
| one game function as a whole | a new file in `src/ps2xRuntime/src/shc` with `PS2_REGISTER_GAME_OVERRIDE` and `runtime.replaceFunction(address, function)`; add it to `src/sources.json`. Copy a small one such as `syncpath_nowait.cpp` |
| one instruction in a game function | an entry in `CHANGES` of `tools/recomp/changes.py` |
| a missing entry point | `config/FIELD.toml`, `BATTLE.toml`, `OPENING.toml` or `main_entries.toml` |
| the speed of one game function | `config/hot_functions.txt` |
| settings for players | `release/launcher/src/launcher.cpp` |

`replaceFunction` only catches calls that go through the function table. Direct calls between translated functions go
past it; see [pitfalls.md](pitfalls.md).

Good habits, all of them learned the hard way:

- Give every change that affects behaviour or speed an off switch (`PS2X_...`) and one log line at the start. Add it to
  [switches.md](switches.md).
- Keep "same picture as before" as the rule for speed work, and prove it with captures.
- Change one thing at a time.
- Keep the last good `out/SHC-<version>` folder until the new one is tested.

### Useful build options

| Option | Use |
|---|---|
| `--only STEP` | one step: check, deps, disc, gen, compile, link, package |
| `--objects REGEX` | compile only the objects whose name fits: a quick test whether a file compiles |
| `--dry-run` | write lists of files, do not compile |
| `--clean` | forget results; with `--only` only of that step |
| `--profile file.pgd` | link with a compiler profile (faster game; see [private-files.md](private-files.md)) |
| `--name NAME` | a second build beside the first, in `out/link-NAME` and `out/SHC-<version>-NAME`; shares the objects that did not change |
| `--zip` | also a zip of the finished folder |
| `--jobs N` | fewer compilers at a time when memory is short |

`out/link/SHC.map` belongs to exactly one `SHC.exe`. Keep both together: addresses from a crash or a profile only make
sense with the right map.

### Test

1. Start it and look at the first 200 lines of the log: every switch says what it is set to.
2. Search the log for `missing-target`, `[fatal]`, `[terminate]`, `FAILED`.
3. Play the scene that was changed.
4. After changes in the drawing: replay captures with the old and the new program and compare the video memory.
5. After changes in threads, order or sound: random play from several saves of both discs, some minutes each, then a
   tour through areas. Count errors, audio underruns and the average speed.

The tools are in `tools/dev`; its [README](../../tools/dev/README.md) has a longer table, and each one explains itself (`py <tool> --help`). They write only to `out/test`. They need saves and captures, which
are private ([private-files.md](private-files.md)).

| Task | Tool |
|---|---|
| Play by itself from a save, with random buttons or a button script | `run/play.py --save <save> --random 7 --secs 240` |
| Visit many areas | `run/areas.py`, then `run/tour.py` |
| Hunt a rare freeze | `run/tour.py --hunt 500` |
| Compare the speed of two builds or two settings | `run/compare.py` |
| Look into a save, start it in another area, bring a story scene back | `run/save.py` |
| Same picture as before? | `testbuild.py replay`, then `picture/check.py` with your captures |
| Record a real battle and play it back | `testbuild.py game --name record --record`, `picture/recorder.py`, `testbuild.py recplay` |
| Look into a capture: pictures, packets, history | `picture/capture.py` |
| Does a list of draws depend on the order of the threads? | `picture/lists.py` |
| Stress the command queue, the uploads, random triangles | `stress/stress.py` |
| VU1 programs and the sound driver against the interpreter | `testbuild.py vu1`, `vu1/check.py`; `testbuild.py iop`, `iop/check.py` |
| Wrong use of memory | `testbuild.py game --name asan --asan` |
| Compiler profile | `testbuild.py game --name count --count`, then `profile/profile.py` |
| Frozen game: the game's threads, memory copies; the program's call stacks | `debug/look.py`, `debug/stacks.py` |
| Missing entry points: all, or the address from a log line | `debug/entries.py`, `debug/entries.py --at <address>` |
| Function at an address of a crash; functions that take the time | `debug/symbols.py`, `debug/hot.py` |
| Read game code, find who uses an address, list the game's files | `debug/disasm.py`, `debug/files.py` |

### Release

1. Raise `SHC_LAUNCHER_VERSION` in `release/launcher/src/version.h`.
2. `py build.py --zip` from a clean clone in a neutral folder such as `C:\build\shc`. The package script stops when a
   file holds the name of the user folder or looks like disc data.
3. Start the finished folder on another PC or at least from another folder, with a fresh `settings.ini`.
4. Update `docs/progress.md` and the player guide `release/README.txt`.
5. The finished program contains translated game code. **Publish the source only, never the program.**

## Starting the game by hand

The launcher starts `game\SHC.exe` with the path of `SLUS_210.41` and sets many switches; the code defaults are not the
same in several cases ([switches.md](switches.md) lists both). So always test through the launcher:

- Add lines to the part `[env]` of `settings.ini`, for example `PS2X_GSDUMP_HISTORY=90`. They win over the launcher's
  own values. An empty value takes the switch away.
- `SHC-Launcher.exe --play 1` or `--play 2` starts without the window. With `--dry-run` behind it nothing starts; `logs\dry-run.txt`
  then holds everything that would be set.
- `PS2X_` variables of your own shell are removed by the launcher.

### Keys

| Key | Action |
|---|---|
| F1 | debug panel, unless `PS2X_PANEL=never` (launcher) |
| F6 | record VU1 runs (`PS2X_VU1_KEY_SAMPLE`) |
| F8 | VU1 check on and off (`PS2X_VU1_AOT_VERIFY_KEY=1`) |
| F9 | capture (`PS2X_GSDUMP`, set by the launcher) |
| F10 | start the memory watch (`PS2X_WATCH_ON_F10`) |
| F11 | full screen |
| Ctrl+F7 | change the disc, only while the game asks for one |

Keyboard as controller, as read in `R/ps2_pad.cpp`; it only works when no controller is connected: arrows and W A S D =
direction buttons, X or Space = cross, C or Esc = circle, Z = square, V = triangle, Q / E = L1 / R1, left / right Shift =
L2 / R2, Enter = start, Tab = select. The second key table in `Kernel/Stubs/Pad.cpp` is not reached, because the first
one always answers.

## Where to start with a bug

First ask for: the log, the area, what was done just before, whether it happens again, and the save.

| Report | First steps |
|---|---|
| Freeze | Search the log for `missing-target`: a missing entry point, by far the most common cause of a new freeze ([pitfalls.md](pitfalls.md)). Else: does `guest_vblank_per_s` still run? If yes, the game waits for something: use the live probe (below). If no, a thread hangs: take the stacks (`tools/dev/debug/stacks.py`, `look.py --threads`). Freeze in a battle: `[fusion-recovery]` lines. At a change of music: `[music-stop]`, `[iop-` lines |
| Black screen, sound goes on | `missing-target` first. Main thread asleep at 0x20A708 is normal, not the cause. Then a screen copy or a fade that waits: F9 and look at the display registers |
| White screen after a battle | the sound driver did not answer a music stop: `[music-stop]` |
| Program gone | `[fatal]` / `[terminate]` lines with addresses; look them up in the right `SHC.map` |
| Wrong picture | F9 at once. Replay the capture with switches off, one by one: `PS2X_GS_FASTRAST=0`, `PS2X_GS_VULKAN=` (empty), `PS2X_GS_WORKERS=2`, `PS2X_VU1_AOT=0`. A fault that goes with one helper or `PS2X_GS_ASYNC=0` is one of order. Picture right in the replay but wrong in the game: also order, or a screen copy |
| Wrong shape or movement of figures | VU0 or FPU arithmetic in the recompiler or its macros, see the recompiler faults in [pitfalls.md](pitfalls.md) |
| Slow | `[frame:rate]`, `[mtvu]`, `[gsfront]`, `[gs:par]` lines: which thread is at 100%? Ask for the processor and other running programs. [performance.md](performance.md) |
| Music too fast, notes that do not end | IOP timers: `[iop-timer]`, `[audio]` lines; `PS2X_IOP_TIMER_ZR`, `PS2X_IOP_TIMER_KEEP` |
| Crackling, gaps | `underruns` in the `[audio]` line; almost always a slow game or a busy PC |
| Voices late | the sound buffer is 0.18 s in the launcher; more than that is not explained yet |
| Controller | `[pad-rumble]` lines; `PS2X_PAD_SQUARE=0`; Sony pad on Bluetooth: vibration is off on purpose |
| Disc change | works only while the game asks; `[disc]` lines say why it was refused. Loading a save of disc 2 with disc 1 in: the game asks at once, or start with "Play disc 2" |
| Saves missing | `[MC]` lines name the folders in use; older copies are in `card-backups` beside the folder `saves`; a folder with `xxxx.xxx` instead of `icon.sys` was cut off while saving |

### What a log contains

`logs\game.log` of the launcher. Most lines have a tag in square brackets.

| Line | Meaning |
|---|---|
| `[frame:rate]` | every 5 seconds. `guest_vblank_per_s` is the speed of the game: 60 = full. `uploads_per_s` = new pictures; 20 or 30 are normal in many scenes |
| `[mtvu]`, `[gsfront]` | how busy the VU1 worker and the GS front thread were |
| `[gs:par]` | drawing helpers, and why the GS thread had to wait (`barrier`) |
| `[audio]` | tempo, fill of the buffer, `underruns` (0 is right) |
| `[iop-timer]`, `[iop-prof]`, `[iop-intr]` | sound processor |
| `[vu1]` | translated, resumed and untranslated runs. Untranslated runs should be close to none |
| `[guest-branch:missing-target]` | a call to an address that has no function: the game will hang |
| `[fatal]`, `[terminate]` | the program ended by a fault |
| `[model-guard]`, `[draw-guard]`, `[music-stop]`, `[fusion-recovery]`, `[battle-victory]`, `[gy-return]`, `[shatter:signal]`, `[scene-video]` | a game fix did something |
| `[disc]`, `[MC]`, `[pad-rumble]` | disc change, memory cards, vibration |

### What an F9 capture contains

`capture_1.bin`, `capture_2.bin`, ... in the folder of `PS2X_GSDUMP`. They hold pictures and memory of the game:
**private, never attach them to a public report.**

| File | Content |
|---|---|
| `.bin` | 4 MB: all video memory |
| `.bin.ram` | 32 MB: the memory of the EE. All addresses in [game.md](game.md) can be read in it directly |
| `.bin.vu1` | 32 KB: VU1 program memory, then data memory |
| `.bin.txt` | display registers and GS state. The list of recent GS events is empty unless `PS2X_GS_DEBUG_HISTORY=1` |
| `.bin.gif` | the next 3000 GIF packets (path, size, bytes): this is what a replay draws |
| `.bin.pre`, `.pre.gif` | only with history: video memory some pictures earlier and the packets since then |
| `.bin.flips`, `.flips.txt` | only with history: video memory at each of the last pictures |

The launcher sets `PS2X_GSDUMP_HISTORY=0`, because the history costs time and memory. For a fault that is over before you can
press F9 set it to 90 (`[env]` in `settings.ini`).

A RAM file can bring a scene back that no save leads to: story flags copied from it into a save start the scene
again ([game.md](game.md), Saves).

### Live probe

The best tool for a hang that cannot be repeated. It is in every build.

    PS2X_PROBE_FILE=C:\test\probe.txt
    PS2X_PROBE_LOG=C:\test\probe.log

The text file is read again whenever it changes, also while the game hangs. One rule per line:

    now w:43fc68 w:[43fd64]+4e4        read once, right now
    every 60 w:43fcc8                  read every 60 pictures
    call 4fc710 a0 a1 s:a1             log every call of a function with its arguments
    call 4fc710 from 4f7fb0 after v0   only from there, and the result
    poke32 43fc68 0                    write once (also poke8, pokef)

Addresses and offsets are hexadecimal. Items are registers or `TYPE:BASE+OFFSET` with the types `w h b f v s x16 x32 x64`; `[...]` follows a pointer. The head of
`R/live_probe.h` has the full list.

`call` only sees calls that go through the dispatcher. A direct call between translated functions is not logged.
