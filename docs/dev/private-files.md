# Private files

These things are needed for work on the port but can not be in the repository: they come from the discs, contain the game's data or belong to one person. Keep them on a drive of your own. **Never publish or pass them on.**

## Must be kept

Nothing in the repository can bring these back.

| What | Size | What for | Make it again |
|---|---|---|---|
| Image of disc 1 (`SLUS_210.41`) | 3.84 GB (3,839,328,256 bytes) | building and playing | from your own disc, for example with ImgBurn |
| Image of disc 2 (`SLUS_210.44`) | 4.37 GB (4,369,350,656 bytes) | playing disc 2, tests of disc 2 | the same |
| Saves: folders `mc0` and `mc1` with `BASLUS-21041-SH2` in them | under 1 MB for 30 saves | your progress; every test starts from a save | only by playing again |

`build.py --only check` says whether an image is the right one. Both images are needed for all tests; for a build of the program alone disc 1 is enough.

**Good saves for tests** cover the whole game. Useful places: the first areas; a town; a dark area; in front of a boss; the end of disc 1; the start, the middle and the end of disc 2; one with the menu full of items. For the tour the hero must be able to walk. Write
down which save is which; the files are only numbered.

## Useful, can be made again

| What | Size | What for | Make it again |
|---|---|---|---|
| F9 captures (`.bin`, `.bin.gif`, `.bin.ram`, `.bin.txt`, `.bin.vu1`) | 40 to 60 MB each | replay: same picture as before? how fast? | press F9 in a heavy or unusual scene, or `tools/dev/run/play.py --f9`. 15 to 20 captures give a good check: field, town, dark area, menu, battle start, magic, glow effects, boss, title, map |
| Hashes of the right pictures (`ref80.json`, belongs to 20 captures) | 6 KB | `tools/dev/picture/check.py --against` | `check.py --write` with a version known to be good |
| VU1 captures | 3.3 MB each, 9 files | `tools/dev/vu1/check.py` | F6, or `run/play.py --env "PS2X_VU1_KEY_SAMPLE=<file>;PS2X_VU1_SAMPLE_AT_SECONDS=100"` |
| Copies of the sound processor's memory | 2 MB each | `tools/dev/iop/check.py` | `tools/dev/debug/look.py <process id> --iop <file>` in a running game |
| Recordings of real battles (`.rec`) | about 1 GB for 8 seconds of a battle | replay at game speed, for changes in the order of drawing | `testbuild.py game --name record --record`, see `tools/dev/picture/recorder.py`. Fits only while the class GS in `gs_frontend.h` stays the same |
| Compiler profile (`.pgd`) | 8 MB | 4 to 6% fewer processor cycles | `tools/dev/profile/profile.py`; takes about 2 hours ([performance.md](performance.md)) |
| Save with story flags changed | 12 KB | brings a scene back that no save leads to, for example the moving picture in GY_05_U | [game.md](game.md), Saves; `tools/dev/run/save.py` |
| Area lists | some KB | tours | `tools/dev/run/areas.py`, from your own disc |
| Player folder `out/SHC-<version>` of the last good version | about 0.5 GB with its `SHC.map` | compare a new version with it; read crash addresses of players | build the tagged version again; the addresses can then differ |

Two notes on them:

- A capture can be replayed with any later version of the port: it holds pictures, packets and memory of the game, not of the program.
- A profile fits only to objects with the same output paths and names ([pitfalls.md](pitfalls.md)). A profile from before the move to `build.py` (2026-12-31) will probably lose large parts. That was *not tested*.

## Not worth keeping

- `out/`: `build.py` makes all of it from the discs again.
- Files copied out of the disc images.
- Logs, screenshots and results of old tests: the numbers that matter are in [performance.md](performance.md) and `docs/progress.md`.
- Builds of single experiments.

## Before you delete a working folder

1. Clone the repository into a new folder.
2. Build with the two images from the backup place, not from the old one.
3. Load a save from the backup and play some minutes.
4. Run one of the tests in `tools/dev` from the clone.
5. Open the images and one save on the backup drive: does the drive read them without errors? `Get-FileHash` before and after copying shows it.

Only then delete the old folder.
