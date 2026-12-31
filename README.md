# Shadow Hearts: Covenant - PC port (beta)

**Shadow Hearts: Covenant** (PS2, USA) as a native Windows program, made by **static recompilation**:
the game's own code is translated from your disc to C++ and compiled for the PC. It is not an emulator
with a disc inside, and there is nothing of the game in this repository.

> **You need your own two discs** of the USA version (SLUS-21041) and make the program yourself, with one
> command. Nothing taken from the discs is included here, and nothing made from them may be passed on:
> the finished program contains translated game code, so please do not upload or share it.

![Progress](docs/progress.svg)

The game can be played from the first scene to the ending on both discs. What works, what does not and what
was fixed is in [docs/progress.md](docs/progress.md).

## Make your own copy

You need Windows 10 or 11 (64-bit), 8 GB of memory, about 4 GB of free disk space (besides the images of your discs) and some patience:
the build takes about 3 to 4 hours on a laptop with 8 GB, less with more memory.

1. Install, all free:
   - [Python 3.11 or newer](https://www.python.org/downloads/windows/)
   - [Git](https://git-scm.com/download/win)
   - [CMake](https://cmake.org/download/)
   - [Visual Studio Build Tools 2022](https://aka.ms/vs/17/release/vs_BuildTools.exe) with **Desktop development with C++**
2. Make an ISO image of each of your two discs (for example with ImgBurn: *Create image file from disc*).
3. In PowerShell:

   ```powershell
   git clone https://github.com/magnusyunus7/Shadow-Hearts-Covenant-PC-port.git
   cd Shadow-Hearts-Covenant-PC-port
   py build.py --disc1 "D:\covenant disc 1.iso" --disc2 "D:\covenant disc 2.iso"
   ```

4. The finished game is in `out\SHC-<version>`. Start `SHC-Launcher.exe` there. You can move that folder
   anywhere; the images must stay on the PC.

The build checks first whether everything is there and says what is missing. If it stops, start the same command
again: finished steps are skipped. More in [docs/building.md](docs/building.md).

## Play

Best with a controller (Xbox, DualShock 4, DualSense). Keys, disc change, saves and known problems are in the
[player guide](release/README.txt).

A processor with at least 6 fast cores and AVX2 is recommended. Measured on a Ryzen 7 5800H, of 60 pictures per
second: 8 cores 60, 6 cores 58 to 59, 4 cores about 57 on average with dips below 40 in fights. A special graphics
card is not needed, only a driver with Vulkan.

## Something went wrong?

Press **Make report file** in the launcher and open an [issue](../../issues/new/choose) with the zip. It holds logs and
settings without your user name. **Never attach disc images, files from the discs, or files from the folder `captures`.**

## What is where

| Folder | Content |
|---|---|
| `build.py` | the one command |
| `src/` | the hand-written part: graphics, vector unit, sound processor, system functions, window |
| `tools/` | the translators for the game code, the vector unit programs and the sound driver |
| `config/`, `patches/` | settings and patch for [PS2Recomp](https://github.com/ran-j/PS2Recomp) |
| `release/` | launcher, player guide, package script, notices |
| `docs/` | findings about the game, progress, build guide |
| `live/`, `scripts/` | the diary of the work: every experiment with its sources and numbers (not needed to build) |

## Licence

GPL-3.0, like PS2Recomp, on which this is built (see `LICENSE`). Other software used is listed in
[release/THIRD-PARTY-NOTICES.txt](release/THIRD-PARTY-NOTICES.txt).
Shadow Hearts is the property of its owners. This is an unofficial fan project, not made or approved by them.
