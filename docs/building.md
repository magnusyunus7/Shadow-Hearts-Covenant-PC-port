# Build guide

This page is for people who want to make their own copy of the port. For changing the code see
[dev/README.md](dev/README.md).

## What you need

| | |
|---|---|
| Discs | your own two discs of the **USA** version (SLUS-21041), as ISO images. Other versions do not work |
| Windows | 10 or 11, 64-bit |
| Processor | with AVX2 (nearly all since 2015). More cores build and play faster |
| Memory | 8 GB. Close browsers and other large programs while it builds |
| Free space | about 4 GB for the build, besides the two images (8.2 GB) |
| Internet | for the tools and the libraries |
| Time | about 3 to 4 hours on a laptop with 8 cores and 8 GB (an estimate: our build ran in several parts); more memory makes it faster, because more files can be compiled at once |

Programs, all free. In PowerShell:

```powershell
winget install -e --id Python.Python.3.12
winget install -e --id Git.Git
winget install -e --id Kitware.CMake
winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

Open a new PowerShell window afterwards. A Visual Studio 2022 with *Desktop development with C++* does as well.

## Build

```powershell
git clone https://github.com/magnusyunus7/Shadow-Hearts-Covenant-PC-port.git
cd Shadow-Hearts-Covenant-PC-port
py build.py --disc1 "D:\covenant disc 1.iso" --disc2 "D:\covenant disc 2.iso"
```

Use a folder with a short path and plain letters, for example `C:\build\shc`, not one that OneDrive synchronises.

The build does this, and says which step it is at:

| Step | What happens |
|---|---|
| check | are all programs there, is there enough space |
| deps | downloads the libraries and PS2Recomp, each with a fixed version and a check, and builds the recompiler |
| disc | checks both images and copies the program files out of disc 1 |
| gen | translates the game code, the programs of the vector unit and the sound driver to C++ |
| compile | compiles about 1,100 files. **This is the long one** |
| link | puts everything together |
| package | makes the finished folder `out\SHC-<version>` |

You can stop it with Ctrl+C or turn the PC off. The same command goes on where it stopped. With `--minutes 60` it stops by
itself after about an hour.

## Play

Start `SHC-Launcher.exe` in `out\SHC-<version>`. You can move that folder anywhere. Keep the two images: the launcher
reads the game's data from them. Keys, saves and the disc change are explained in `README.txt` there.

When the game runs, the rest of the folder `out` can be deleted. Keep it if you want to build newer versions: then only
what changed is compiled again.

**Keep the finished game for yourself.** It contains code translated from your disc.

## Update to a newer version

```powershell
git pull
py build.py
```

The images are remembered. Then copy the folder `saves` from the old game folder into the new one.

## When something goes wrong

| Message or problem | What to do |
|---|---|
| `Something is missing` | install what it names, open a **new** PowerShell window, start again |
| `this is not a disc of Shadow Hearts: Covenant, USA version` | only SLUS-21041 works |
| `is not an ISO image with 2048 bytes per sector` | make an ISO (not BIN/CUE or CHD) from your disc |
| `is not as expected. The image is damaged` | read the disc again; clean it before |
| A download fails | start the same command again |
| The compiler stops with `out of memory` or `C1060`, `C1002` | close other programs and use `--jobs 1` |
| The PC is too slow to use meanwhile | `--jobs 2` |
| It still does not work | open an [issue](../../../issues/new/choose) with the last lines of the output. **Never attach files from the discs or from `out\gen`** |

Some virus scanners check every new file and make the build much slower. Nothing has to be switched off, it only takes
longer.
