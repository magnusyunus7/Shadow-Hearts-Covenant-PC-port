# Developer tools

Everything to test, measure, record and look into a build made by `build.py`. Each tool explains itself: `py tools/dev/<tool> --help`.
What is known about the program itself is in [docs/dev](../../docs/dev/README.md).

Needed: Windows, Python 3.11 or newer, a finished `py build.py` (some tools need only parts of it), and for most tests a save and
captures of your own ([private files](../../docs/dev/private-files.md)). Results go to `out/test/`, never anywhere else. Your own memory card
and settings are not touched; saves are copied.

`<save>` = one save file, for example `saves\mc0\BASLUS-21041-SH2\SH2-003`. Start all commands in the folder of the repository.

## I want to ...

| ... | Command (`py tools/dev/` in front) |
|---|---|
| **Play and test** | |
| play by itself from a save for 4 minutes: speed, errors, sound gaps, freezes | `run/play.py --save <save> --random 7 --secs 240 --shots 30` |
| the same for several saves, disc 2 | `run/play.py --disc 2 --save <save> --save <save> --random 7` |
| start a save and play myself | `run/play.py --save <save> --secs 0 --sound` |
| see what would be started | `run/play.py --save <save> --dry-run` |
| change settings for a test | add `--env "PS2X_GS_EDGE=0;PS2X_VU1_AOT=0"` ([all switches](../../docs/dev/switches.md)) |
| make random button input as a file | `run/pad.py 7 600 out/test/random.txt` |
| a list of the areas on my disc | `run/areas.py 1 --every 6 > out/test/areas.txt` |
| visit these areas, one line of results each | `run/tour.py out/test/areas.txt --save <save>` |
| look for a rare freeze | `run/tour.py out/test/areas.txt --save <save> --hunt 500` |
| **Scenes and saves** | |
| see where a save is | `run/save.py show <save>` |
| start in another area | `run/save.py area <save> RE_00_U out/test/at-re` |
| play a story scene again that no save leads to | `run/save.py differ` and `flags` with the `.ram` of an F9 capture, then `run/play.py --pad tools/dev/run/pads/talk.pad` |
| walk into the final boss from the last save | `run/play.py --disc 2 --save <save> --pad tools/dev/run/pads/final-boss.pad --secs 330` |
| **Speed** | |
| compare two builds in turn: speed, processor cycles per thread | `run/compare.py out/test/areas4.txt --save <save> --a old/SHC.exe --b out/link/SHC.exe` |
| compare a setting | `--b "out/link/SHC.exe+PS2X_GS_EDGE=0"` |
| compare when the PC is busy | add `--busy 6` |
| compare inside one running game (most exact) | `testbuild.py game --name ab --define LEAN_AB`, then `run/compare.py ... --a out/test/bin/SHC-ab.exe --switch` |
| see which functions take the time | `run/play.py ... --env PS2X_PROFILE=prof.txt`, then `debug/hot.py out/link/SHC.map out/test/play/prof.txt` |
| **Pictures** | |
| make a capture after 60 s | `run/play.py --save <save> --random 7 --f9 60` (or press F9) |
| look into a capture | `picture/capture.py info <capture>`, `png`, `flips` |
| is the picture the same as before my change? | `testbuild.py replay`, `testbuild.py replay --src ..\shc-old --name old`, `picture/check.py <captures> --against out/test/bin/replay-old.exe` |
| the same against saved hashes | `picture/check.py <captures> --write good.json`, later `--against good.json` |
| does the picture depend on the order of the threads? | `picture/lists.py sprites 200`, `palettes 100`, `edge 50` |
| record a real battle and draw it again | `testbuild.py game --name record --record`, `run/play.py --exe out/test/bin/SHC-record.exe ...` (see `picture/recorder.py`), `testbuild.py recplay`, `out\test\bin\recplay.exe cpu 3 <file.rec> flat` |
| **Parts of the program alone** | |
| command queue under stress | `stress/stress.py queue` |
| threads for texture uploads under stress | `stress/stress.py upload` |
| random triangles, old against new code | `stress/stress.py triangles --secs 60`, with `--src ..\shc-old` against another checkout |
| do these tests find mistakes? | `stress/stress.py queue --mistakes`, `upload --mistakes` |
| translated VU1 programs against the interpreter | `testbuild.py vu1`, `vu1/check.py <VU1 captures>` |
| translated sound driver against the interpreter | `testbuild.py iop`, `iop/check.py <dump>` |
| find the first wrong use of memory | `testbuild.py game --name asan --asan`, `run/play.py --exe out/test/bin/SHC-asan.exe ...` |
| **A freeze or a crash** | |
| what do the game's own threads wait for? | `debug/look.py <process id> --threads` |
| where do the program's threads stand? | `debug/stacks.py <process id> out/link/SHC.map --all` |
| copy the memory of a frozen game | `debug/look.py <process id> --ram out/test/a.ram --iop out/test/a.iop` |
| watch a value or a call while the game runs | live probe: write rules into `out/test/<tag>/probe.txt`, read `probe.log` ([guide](../../docs/dev/README.md)) |
| `missing-target` in the log | `debug/entries.py --at <address>` |
| find missing entry points before they freeze the game | `debug/entries.py` |
| which function is at this address of a crash? | `debug/symbols.py out/link/SHC.map exe+0x<offset>` |
| read the game's code; who uses an address? | `debug/disasm.py 290f70 +40`, `debug/disasm.py --uses 43fc68` |
| files in the game's packages | `debug/files.py list --find GY_05`, `out`, `scan` |
| **Compiler profile** | |
| make a new one | the five steps in `profile/profile.py --help` |
| keep the counts of a file that moved | `profile/samename.py <new.obj> <old.obj>` |

## Good to know

- **Only one game at a time.** The tools stop when another SHC runs, also when you start one during a test. `SHC_STOP_IF=other.exe` adds
  programs that must not be disturbed.
- **Do not minimise the test window.** A minimised game is slower and shows nothing. The tools open it again, behind your other windows.
- **Speed**: 60 vblanks/s is full speed, so two fast builds look the same. Compare the cycles, and only numbers from the same
  `compare.py` run. A laptop gets slower when it is warm; the turns (ABBA) take care of that.
- **Tests start the game muted**, as `out/test/SHC-quiet.exe`: Windows remembers the mute for this file name only.
- **When a game does not start** the tools try five times, at most 90 seconds each, then they say why and stop.
- **"errors"** are lines of the log with words such as `missing-target`, `exception` or `CHECK:`; "0 mismatches" is none.
- `.map` and `.exe` belong together. Keep both of every version you give to somebody.
- An older checkout beside this one is the easiest way to compare: `git worktree add ..\shc-old <commit>`.
- Captures, saves, recordings, memory copies and profiles hold parts of the game. **Never commit them.** `out/` is ignored by git.

`SHC_ROOT` and `SHC_TEST_OUT` let the tools work with another checkout or write to another drive. If several people or programs share a PC with
little memory, `SHC_COMPILE_LOCK=<folder>` lets only one compiler run at a time.
