# Live build snapshot

The playable Windows build (`ps2EntryRunner.vulkan-titlesimd.exe`, started by
`run-titlesimd-test.cmd`, 2026-12-06; each build's section below says what it adds) is linked by hand from
the normal CMake build of the patched PS2Recomp tree plus hand-built objects from
several experiments. This folder records the source of each hand-built object as it
was compiled on 2026-12-03 (later builds: dates in their sections). It is a snapshot, not a build: the scripts still point at
the local experiment folders (`%WORK%`) and at the port tree (`%PORT%`).

Nothing here is derived from the game. Recompiled game functions, overlay banks,
translated VU1 programs and game binaries are left out. For each patched game-code
object, the script that patches the generated code is kept instead.

## Runtime objects

| Linked object | Source here | Based on (port file) | What it adds |
|---|---|---|---|
| `GS_SHATTER.obj` | `gs-shatter/GS.cpp`, `field_snapshot.inc`, `build.py` | `src/lib/Kernel/Stubs/GS.cpp` | `sceGsSetDefStoreImage` block unit fix; recovers a blank screen-shatter readback |
| `EeScheduler.obj` | `battle-stall/EeScheduler.cpp`, `battle_stall.h`, `scheduler_capture.inc`, `build.py` | `src/lib/Kernel/EeScheduler.cpp` | Battle stall watchdog that can save RAM on request |
| `PS2_MEMORY.obj` | `memory/PS2_MEMORY.cpp` (flags: `PS2_MEMORY.rsp`) | `src/lib/ps2_memory.cpp` | VIF1/VU1/GIF worker thread (MTVU); retail GS revision in `GS_CSR`; EE Timer 0 paced to real time |
| `PS2_MEMORY.obj` (shatter-fix build) | `capture/PS2_MEMORY.cpp`, `build_capture.py` | `memory/PS2_MEMORY.cpp` | Same, plus a longer F9 history: the VRAM and display registers at each of the last `PS2X_GSDUMP_HISTORY` flips (default 90) |
| `shatter_signal.obj` | `shatter-fix/shatter_signal.cpp`, `build_shatterfix.py` | new | Battle-entry glass shatter: keeps the battle's "ready" signal until the effect can take it (see below) |
| `syncpath_nowait.obj` | `syncpath/syncpath_nowait.cpp`, `build_syncpath.py` | new | `sceGsSyncPath(0)` answers without waiting for the VU1 worker to drain (see below) |
| `GS_CPU_BACKEND.obj` (gsraster build) | `gs-raster/splice.py` + `*.inc`, `build_bench.cmd` (with `EXTRA_CL=/arch:AVX2`), `build_gsraster.py` | `gs-cpu-backend/gs_cpu_backend.cpp` (saved as `GS_CPU_BACKEND.orig.cpp` next to `splice.py`) | Fast rasteriser paths, same pixels (see below) |
| `iop_memory.obj`, `iop_emulator.obj` (audio build) | `audio/iop_spu2.h`, `audio_stretch.h`, `build_audio.py` | `ps2xIOP/src/emulator` (the two files that include `core/iop_spu2.h`; the headers go in `core/`) | SPU2 output stretched to real time (see below) |
| `PS2_RUNTIME_FUSION.obj` | `runtime/ps2_runtime_fusion.cpp`, `battle_assist.h` | `src/lib/ps2_runtime.cpp` | Battle attack-stall recovery for every command, fusion and voice recovery, worker-safe VU1 callbacks |
| `PS2_RUNTIME_FUSION.obj` (exitloop build) | `exitloop/ps2_runtime_fusion.cpp`, `live_probe.h`, `build_exitloop.py` | `runtime/ps2_runtime_fusion.cpp` (vuaot copy) | Graveyard return fix and the live probe (see below); linked into the audio build as `ps2EntryRunner.vulkan-exitloop.exe` |
| `PS2_RUNTIME_FUSION.obj`, `PS2_MEMORY.obj`, `ps2_vif1_interpreter.obj`, `ps2_pad.obj` (fast build) | `fast/` (see "Faster field build" below) | exitloop runtime, `capture/PS2_MEMORY.cpp`, `src/lib/ps2_vif1_interpreter.cpp`, `src/lib/ps2_pad.cpp` | Field speed-ups; linked as `ps2EntryRunner.vulkan-vifunpack.exe` |
| `GS_CPU_BACKEND.obj` (titlesimd build) | `titlesimd/GS_CPU_BACKEND.cpp`, written by `titletri/patch_titletri.py` and then `titlesimd/patch_titlesimd.py` (+ `simd_tri.inc`); each folder's `build_bench.cmd` (`/arch:AVX2`) and `build_*.py` | `gstitle/GS_CPU_BACKEND.cpp` | Fast 4-bit palette-in-alpha sampling and 8-pixel (AVX2) triangle spans, same pixels (see below) |
| `GS_FRONTEND.obj`, `GS_CPU_BACKEND.obj`, `PS2_MEMORY.obj`, `iop_*.obj`, `ps2_vif1_interpreter.obj`, `vu_core.obj` (speedpack build) | `vsyncsnap/`, `t4upload/`, `dmapool/`, `ioptrim/`, `vifbulk/`, `kickbulk/` (each: `patch_*.py`, the patched file, `build_*.py`); `speedpack/build_speedpack.py` links them | `gsasync2/GS_FRONTEND.cpp`, `titlesimd/GS_CPU_BACKEND.cpp`, eetimer2's `PS2_MEMORY.cpp`, tickbudget's IOP sources, `fast/ps2_vif1_interpreter.cpp`, `vu1/vu_core.cpp` | Six exact speed-ups with their own off switches (see "Speed pack" below) |
| `iop_emulator.obj` (iopfast build) | `iopfast/iop_emulator.cpp` and `iopfast/iop_memory.h`, written by `iopfast/patch_iopfast.py`; `iopfast/build_iopfast.py` links them onto the speedpack build | `ioptrim/` sources | IOP interpreter fast path (see "IOP fast path" below) |
| `iop_emulator.obj`, `PS2_RUNTIME_FUSION.obj` (gtlite build) | `gtlite/iop_emulator.cpp` + `gtlite/iop_spu2.h` (iopfast sources plus the SPU2 clock change) and `gtlite/live_probe.h` (spellstall's runtime is otherwise unchanged), written by `gtlite/patch_gtlite.py`; `gtlite/build_gtlite.py` | `iopfast/`, spellstall's runtime and `live_probe.h` | Two small game-thread savings (see "Lighter game thread" below) |
| `GS_FRONTEND.obj` | `gs-frontend/GS_FRONTEND.cpp` | `src/lib/gs/gs_frontend.cpp` | Vulkan sprite path hooks and worker sync points |
| `GS_CPU_BACKEND.obj` | `gs-cpu-backend/gs_cpu_backend.cpp` | `src/lib/gs/gs_cpu_backend.cpp` | Textured replay support for the Vulkan path |
| `gpu_replay.obj`, `vk_loader.lib` | `vulkan/gpu_replay.cpp`, `gpu_replay.h`, `sprite.hlsl`, `vulkan.def` | new | Vulkan GS sprite replay; `vk_loader.lib` is `lib /def:vulkan.def` |
| `vu_core.obj` | `vu1/vu_core.cpp`, `vu1_aot_rt.h` | `src/lib/vu/ps2_vu1_core.cpp` | VU1 interpreter shortcuts plus the runtime for translated programs |
| `vu1_aot_programs.obj` | generated by `vu1/aot_gen.cpp` (not kept) | new | VU1 microprograms translated to C++ ahead of time |
| `ps2_vu1_upper.obj`, `ps2_vu1_lower.obj`, `PS2_GS_MEMORY.obj` | unchanged port files | port | Compiled with `/arch:AVX2 /GL` |

## Game-code objects (scripts only)

| Folder | Linked objects | Change to the generated code |
|---|---|---|
| `game-code-patches/ring-tutorial` | `unity_666`, `unity_731` | Regenerates the FIELD overlay with two more entry points (`FIELD.toml`) |
| `game-code-patches/lantern-entry` | `unity_666`, `unity_837` | ring-tutorial's `FIELD.toml` plus an entry at `0x514320` (called right after getting the lantern) |
| `game-code-patches/battle-assist` | `unity_656`, `unity_662` | Optional battle assist around actor HP/MP/SP writes |
| `game-code-patches/blessed-light-fix` | `unity_334` | Effect packet emitter counts only active entries and skips empty records; sizer constants corrected |
| `game-code-patches/soul-charge` | `unity_247`, `register_functions` | Resume entry at `0x290f70` |
| `game-code-patches/battle-entry` | `unity_613`, `unity_644` | Rebuilds the BATTLE entry units after the overlay config change |
| `game-code-patches/battle-rng` | `rng-unity_101` | Guest RNG at `0x232cc8` recompiled from `main.toml` |
| `game-code-patches/gy-entry` | `unity_666`, `unity_783` | lantern-entry's `FIELD.toml` plus an entry at `0x4ecd30` (Graveyard freeze) |
| `game-code-patches/thunk-entry` | 42 FIELD units (`unity_666` bank and the units holding the 58 functions) | gy-entry's `FIELD.toml` plus 58 thunk entries (town freeze at `0x513600`; `find_thunks.py` finds them) |
| `game-code-patches/main-entry` | ZMAIN bank unit (`unity_898`) plus one new unit for `sub_00290F60` | `main_overlay_entries.toml` plus an entry at `0x290f70` (array constructor called by FIELD) |
| `game-code-patches/gy-seam` | `unity_818` | Floor point-in-triangle test `0x505850` accepts points on a triangle edge (Graveyard intro) |

## Tools

* `vu1/aot_gen.cpp` and `gen_*.cpp`: the VU1 translator. `build_gen.cmd` builds it; run it
  with `--jr=8d0,1100` on VU1 captures to produce `vu1_aot_programs.cpp`.
* `vu1/compare.py`, `fuzz_compare_aot.py`, `fuzz_main.cpp`, `vfy_replay.cpp`: replay, fuzz
  and in-game verification against the interpreter.
* `trace/trace_hook.cpp`: function-entry trace, judgement-ring probe and memory-write watch
  (`run-vuaot-test.cmd --trace`). `ring_burst.py` analyses its RAM bursts.
* `capture/flipview.cpp`: turns an F9 flip history (`<capture>.bin.flips`) into one PNG
  per flip and prints a change and "confetti" score per flip, so a glitch frame stands out.
* `capture/gsreplay.cpp`: replays one GIF packet file onto one VRAM snapshot through the
  live GS frontend (CPU or Vulkan) and writes the resulting VRAM.
* `launchers/`: `run-vu16m-test.cmd` (vu16 plus the music speed fix), `run-vu16-test.cmd` (ownz plus two more VU1 programs on the helper threads, runs finished in order), `run-ownz-test.cmd` (robust plus blur and glow sprites on several threads), `run-robust-test.cmd` (gsown plus
  messages for rare failures, pad released when minimized), `run-gsown-test.cmd` (vu1mt plus feedback draws in the helper ring),
  `run-vu1mt-test.cmd` (safety plus VU1 drawing programs on three threads), `run-safety-test.cmd` (printfix plus card backup,
  cut-off save repair, Esc no longer quits, VU0 math fixes), `run-printfix-test.cmd` (disctray plus right menu numbers), `run-disctray-test.cmd` (gsupload plus the disc change working at the game's disc 2 screen),
  `run-gsupload-test.cmd` (logasync plus faster drawing: uploads in drawing order, palettes decoded once),
  `run-logasync-test.cmd` (iopaot plus the run log written in the background),
  `run-iopaot-test.cmd` (scan3 plus the sound driver translated ahead of time),
  `run-scan3-test.cmd` (vu1all plus lighter music in some areas), `run-vu1all-test.cmd` (newprog plus every other VU1 program in the game translated),
  `run-newprog-test.cmd` (playlog plus one more translated VU1 program, for a heavy area),
  `run-playlog-test.cmd` (vifimg plus kept play logs, per-program VU1 times and F6 VU1 recording),
  `run-vifimg-test.cmd` (vu1reset plus texture-upload pieces wrapped in one reused buffer),
  `run-vu1reset-test.cmd` (iopcalls plus VU1 runs that clear the interpreter timing arrays
  only after interpreted work),
  `run-iopcalls-test.cmd` (gifdirect plus cached IOP library lookups and the instruction ending
  an IOP fast batch run at once),
  `run-gifdirect-test.cmd` (fiopoll plus VU1 and VIF1 GS packets passed on without a copy),
  `run-fiopoll-test.cmd` (schedlite plus the game's file module polling for commands every 1 ms),
  `run-schedlite-test.cmd` (spu2batch plus lighter EE scheduler event passes),
  `run-spu2batch-test.cmd` (spu2ref plus silent sound voices stepped once per mix call),
  `run-spu2ref-test.cmd` (dmarun plus the SPU2 object found without a start-up check),
  `run-dmarun-test.cmd` (libid plus chain DMA copies in contiguous runs),
  `run-libid-test.cmd` (heaphint plus IOP import calls found by library id),
  `run-heaphint-test.cmd` (inline plus a shorter guest malloc walk),
  `run-inline-test.cmd` (hotstatic plus the game code's register helpers inlined),
  `run-hotstatic-test.cmd` (onelookup plus hot-path settings read once and kept),
  `run-onelookup-test.cmd` (spu2silent plus one function lookup per guest call),
  `run-spu2silent-test.cmd` (iopfast2 plus released sound voices stepping in one go),
  `run-iopfast2-test.cmd` (iopvoice plus a faster IOP interpreter loop),
  `run-iopvoice-test.cmd` (iopret plus sound driver loops skipping idle voices),
  `run-iopret-test.cmd` (vu1reg plus lighter sound CPU returns and import calls),
  `run-vu1reg-test.cmd` (steady plus leaner translated VU1 programs),
  `run-steady-test.cmd` (smooth plus every game frame shown, evenly),
  `run-smooth-test.cmd` (darkbat plus steadier music in slow scenes),
  `run-darkbat-test.cmd` (nolog2 plus dark-area battle VU1 programs, no clock catch-up),
  `run-nolog2-test.cmd` (present plus lighter game code),
  `run-present-test.cmd` (menusprite plus a screen that keeps up in busy menus),
  `run-menusprite-test.cmd` (rtsmooth plus a faster in-game menu),
  `run-rtsmooth-test.cmd` (timerbatch plus a smoothed game clock catch-up),
  `run-timerbatch-test.cmd` (iopscan with EE timer batching back on),
  `run-iopscan-test.cmd` (shard plus the sound driver's channel scans skipping idle
  channels),
  `run-shard-test.cmd` (gifpool plus shatter pieces on the GS helpers),
  `run-gifpool-test.cmd` (heapfast plus reused GIF packet buffers),
  `run-heapfast-test.cmd` (gsbattle plus a faster guest heap and EE timer switch reads),
  `run-gsbattle-test.cmd` (cdseek plus five changes that lighten the GS thread),
  `run-cdseek-test.cmd` (dsrumble plus the fix for battles with no characters),
  `run-dsrumble-test.cmd` (discswap2 plus DualShock 4 / DualSense vibration),
  `run-discswap2-test.cmd` (rumble plus disc changes, Ctrl+F7 at the game's disc prompt),
  `run-rumble-test.cmd` (stickfix plus controller vibration),
  `run-stickfix-test.cmd` (entryfix plus full-range diagonal stick pushes),
  `run-entryfix-test.cmd` (thunkfix plus the main-program entry at `0x290f70`),
  `run-thunkfix-test.cmd` (gtlite plus the town freeze fix, 58 FIELD thunk entries),
  `run-gtlite-test.cmd` (iopfast plus the two game-thread savings; `--no-lite` = iopfast),
  `run-iopfast-test.cmd` (speedpack plus the IOP fast path; `--no-fast` = speedpack,
  `--check` compares), `run-speedpack-test.cmd` (titlesimd plus the speed pack; `--all-off` = titlesimd),
  `run-vifbulk-test.cmd`, `run-kickbulk-test.cmd`, `run-dmapool-test.cmd`, `run-ioptrim-test.cmd`,
  `run-vsyncsnap-test.cmd`, `run-t4upload-test.cmd` (titlesimd plus one speed-pack part each),
  `run-vuaot-test.cmd` (options and off switches), `run-gsfront-test.cmd` (timing plus
  the GS front thread), `run-timing-test.cmd` (vudim plus
  the bounded vblank debt, idle skip on, and the probe for frozen games), `run-vudim-test.cmd` (the lantern build plus the
  dark-area VU1 programs), `run-lantern-dump-test.cmd` (saves untranslated VU1 programs), `run-lantern-test.cmd` (gstitle
  plus the lantern freeze fix, idle skip and EE timer batching off), `run-gstitle-notiming-test.cmd`
  and `run-gstitle-notitle-test.cmd` (gstitle with the timing or the title changes off), `run-gstitle-test.cmd` (the
  fast build plus the title speed-up and full-resolution picture), `run-fast-test.cmd` (the
  exitloop build with the field speed-ups, F9 history off), `run-exitloop-test.cmd`
  (the current playable build: the audio build plus the Graveyard return fix and the live probe),
  `run-audio-test.cmd` (gsraster plus smooth audio; `--no-fix` = old sound output),
  `run-gsraster-test.cmd` (syncpath plus the fast rasteriser; `--no-fix` = old rasteriser),
  `run-syncpath-test.cmd` (`--no-fix` turns the speed-up off, `--verify-key` adds the F8
  VU1 check), `run-shatterfix-test.cmd` (the same without the speed-up), `run-capture-test.cmd`
  (vuaot with the long F9 history) and the shared `run-vulkan-test.cmd`.
* `link/vuaot-link.rsp`, `link/shatterfix-link.rsp`, `link/syncpath-link.rsp`,
  `link/gsraster-link.rsp`, `link/audio-link.rsp`: the final link commands, with local
  folders as placeholders.
* `gs-raster/gsbench.cpp`, `verify_all2.sh`, `abenv.sh`: replay F9 GS captures through the
  rasteriser offline, compare the resulting VRAM with the old rasteriser and time A/B runs;
  `hotaddr.py`, `fnsamples.py`, `disasm.cmd` turn profiles into per-function and
  per-instruction hotspots.
* `audio/test_stretch.cpp` (`build_test.cmd`): offline test of the audio stretch at full speed,
  a third and half speed, a sudden slowdown and repeated stalls.

## Battle-entry shatter fix

The glass-shatter effect at the start of a battle (per-frame method `0x3E6710`) waits in
its state 2 for a signal that BATTLE.BIN sends once, through `0x3E7260`, when the battle
has finished loading. The signal expires after 9 frames. A PS2 loads the battle from disc,
so the effect is already waiting; the port loads it at once, the signal arrives during the
crack animation and is lost, and the effect stays alive for the rest of the battle and
the scenes after it. It keeps uploading its 16-bit screenshot to GS block `0x2A00` every
frame, which is also where the pause screen keeps its 24-bit screen grab, so pausing and
skipping a cutscene after a battle showed a frame of colored garbage. The fix resets the
signal's timer while the effect is still in states 0, 10 or 1. The generated vtable thunk
`0x3EA9B0` calls the method directly, so it is replaced too.

## Battle speed-up: no worker drain in sceGsSyncPath

The game calls `sceGsSyncPath(0, 0)` (wrapper `0x200D90`) from its frame loop (`0x409CC0`)
and its draw code to wait until DMA, VIF1 and the GIF are idle. The runtime stub reads
`GIF_STAT`, and with the VU1 worker thread that read waits until the worker has finished
everything queued, because `GIF_STAT` reports the PATH3 mask the worker owns. The stub only
tests the path-active bits (`0xC00`), which the port never sets, so the wait changed nothing
but cost the game thread 35-60% of its time in battles while the worker was only half busy.
The replacement gives the same answer without reading `GIF_STAT`. Queued work was copied
when it was kicked, later accesses to worker state still sync on their own, and the worker
stays at most two vblanks behind.

## Fast GS rasteriser (gsraster build)

`splice.py` builds `GS_CPU_BACKEND.cpp` from the original backend and the `.inc` files. Draws
and uploads in the formats stored in 32-bit pages (CT32, CT24, Z32, Z24 and the T8H/T4HL/T4HH
palette formats) compute the swizzled address once per row and use sampler and pixel-writer
templates specialised per texture format; the parallel draw threads read textures straight
from VRAM, which is safe because a run never samples pages written earlier in the same run.
Sprites that sample their own frame buffer (the 128x128 effect passes) are split across the
draw threads when every pixel reads only its own texel, and the serial texture cache is
rebuilt to the state a serial draw would leave. Each pixel still has exactly one owner thread.
All saved battle captures give the same VRAM as the old rasteriser with 1, 4 and 8 threads.

## Smooth audio (audio build)

The SPU2 renders 48 kHz frames as emulated time advances, so in a battle running at a third
of real time the host audio callback got a third of the sound it needed and played gaps.
`audio_stretch.h` stretches what the SPU2 produced to fill real time with WSOLA (40 ms
segments, 8 ms crossfades, each placed within 15 ms where it best matches the previous one), so
the pitch is unchanged. The tempo follows the measured production rate and slows further when
less than about 0.1 s is buffered. When the game keeps up, the tempo is exactly 1 and the
output equals the input. The buffer target is 150 ms (`PS2X_AUDIO_TARGET_MS`).
`PS2X_AUDIO_STATS=1` prints the rate, tempo and buffer level every 2 s.

## Graveyard return fix (exitloop build)

The Graveyard (`GY_00_D`) leaves through script `op20(1)`, "go to the previous map", which reads
the previous-map slot of the `GS` game-state record (+0x20 name, +0x66 entry, +0x68 position).
Only `3F4F20`, run when the Graveyard is entered through the menu object, fills that slot. A
story script that enters with a plain `op20("GY_00_D")` (seen from the hotel, `SA_00_U`) leaves it
empty, so `3F7C40` falls back to the current map and the Graveyard reloaded itself forever.
After `4FC630` records the map being left (its call to `3F8280` at `0x4fc674`), a named change to
`GY_00_D` now copies name, entry and position into the previous slot the same way `3F4F20` does,
and logs `[gy-return]`. `PS2X_ZONE_LOG=1` adds field event and script-command logging.

## Live probe (exitloop build)

`live_probe.h` hooks guest calls in `dispatchGuestBranch` and is driven by a text file the game
rereads whenever it changes (`PS2X_PROBE_FILE`, output in `PS2X_PROBE_LOG`; the launcher uses
`probe.txt` and `probe.log` next to the exe). Rules: `call <target> [from <src>] [after] [max N]
items...`, `every <frames> [max N] items...`, and `poke32/poke8/pokef <addr> <value>` (applied
once per reload). Items are register names or `TYPE:BASE[+OFF]` with TYPE `w h b f v s x16 x32
x64` and BASE a register, an address or `[BASE+OFF]`. A bug can be investigated while the game
sits at it, without rerunning.

## Faster field build (fast build)

In the field the game ran at about a third of full speed (Southampton `SA_01_U`: 20.6 to 21.5
guest vblanks/s of 60). A profile showed the VIF1/VU1/GIF worker thread busy 100% of the time and
the game thread waiting on it, so most of the gain comes from taking work off that thread.
`run-fast-test.cmd` measured 28.2 vblanks/s on both runs (+34%). Each step stacks on the previous
build, with its own off switch:

| Step | Folder (build script) | Change | Off switch |
|---|---|---|---|
| F9 flip history off | `fast/PS2_MEMORY.cpp` | The history copied every GIF packet and 4 MB of VRAM per flip and waited for the GS thread at each flip, all on the worker (~13%). F9 then writes no flip history. | `PS2X_GSDUMP_HISTORY=90` turns it back on |
| Deeper GS command queue | same | `PS2X_GS_QUEUE_FORCE=4096` replaces the shared launcher's `PS2X_GS_QUEUE=512` (the worker waited on the GS thread ~9% of its time) | leave `PS2X_GS_QUEUE_FORCE` empty |
| Vblank-wait idle skip | `fast/ps2_runtime_fusion.cpp` (`build_idleskip.py`) | The main loop's vblank wait (call to `0x220400` from `0x40a21c`) credits 16384 EE cycles per pass, so idle waiting reaches the next vblank sooner | `PS2X_SHC_IDLE_SKIP=0` |
| EE timer batching | `fast/PS2_MEMORY.cpp` (`build_eetimer.py`) | Timer cycles are accumulated and applied when the next timer interrupt is due or a timer register is read or written | `PS2X_EE_TIMER_BATCH=0` |
| Faster UNPACK lanes | `fast/ps2_vif1_interpreter.cpp` (`build_vifunpack.py`), linked ahead of `ps2_runtime.lib` | Same values; the old per-lane loop stalled on a store-forward per lane. +6% in an A/B | `PS2X_VIF_UNPACK_FAST=0` |

### Title screen speed-up and full-resolution picture (gstitle build)

`run-gstitle-test.cmd` is the fast build with `gstitle/GS_CPU_BACKEND.cpp` (claude-gsraster's
rasteriser plus the changes below), linked as `ps2EntryRunner.vulkan-gstitle.exe`
(`build_bench.cmd` with `EXTRA_CL=/arch:AVX2`, then `build_gstitle.py`).

* Title screen: the GS thread was the limit. Each frame uploads one 640x448 T8H layer and four
  large T4HH layers (about 2.5 million pixels) in single calls, written by one thread while the
  draw helpers waited, then draws them with bilinear filtering. Whole rows of large T8H/T4HL/T4HH
  uploads are now written by a small thread pool, and palette-alpha texels are read inline in the
  sampler. An F9 capture of the title replays 1.45 times faster with the same VRAM hash; in game
  the title went from about 17 to about 24 frames/s. `PS2X_GS_TITLE_FAST=0` turns both off.
* Picture: the game runs in interlaced field mode (`SMODE2=1`) but draws full 448-line frames.
  Presentation kept only the even or the odd lines on alternate vsyncs, which halved the vertical
  resolution and made the picture bounce one line. All lines are shown now (what an interlaced TV
  combines). `PS2X_PRESENT_FIELDS=1` gives the old per-field output.

### Lantern freeze fix and timing suspects

Right after getting the lantern, entering the dark area froze the game: the main program calls
`0x514320` in the FIELD overlay (JAL from `0x3f95bc`), and PS2Recomp had folded that function into
the one before it (`0x513a70`), so it had no entry and the main thread stopped
(`[guest-branch:missing-target] ... target=0x514320`). `game-code-patches/lantern-entry` regenerates
the overlay with that entry (`build.cmd`: `ps2_recomp.exe`, `scripts/ovlbank.py`, then `build.py`),
linked as `ps2EntryRunner.vulkan-lantern.exe`. Only the bank table and the `0x513a70` unit change.

Two other stalls showed up with the fast build's timing changes on: a battle that never showed its
characters, and a field freeze with the main thread polling the sound driver's request queue
(`0x3b8270`, `sdrv_iop`) forever. Neither happened with idle skip and EE timer batching off, so
`run-lantern-test.cmd` turns both off until they are fixed. The title changes were cleared: five
battle captures replay to the same VRAM with `PS2X_GS_TITLE_FAST` on and off.

### Dark-area speed-up (vudim build)

In the dark area after the lantern the game runs a VU1 program at `0x1e8` that differs from every
translated one, so it ran in the interpreter (`[vu1] ... untranslated 01e8=9449ms` per 10 s).
`run-lantern-dump-test.cmd` saved it (`PS2X_VU1_AOT_DUMP`, `vu1-aot-dim.bin`). `vudim/build_vudim.cmd`
regenerates `vu1_aot_programs.cpp` with `aot_gen.exe --jr=8d0,1100` over `domremy-vu1.bin`,
`battle-vu1.bin`, `research/vu1-collapse.bin`, `vu1-aot-missing.bin` and `vu1-aot-dim.bin`
(17 programs; the first four inputs alone give the earlier 15), then links the lantern build with it
as `ps2EntryRunner.vulkan-vudim.exe` (`run-vudim-test.cmd`). The generated file is not kept (game
microcode). `run-vudim-test.cmd --verify-key` turns on the F8 shadow-interpreter check.

### Bounded vblank debt and a probe that works in a frozen game (timing build)

`run-timing-test.cmd` is the vudim build with `timing/EeScheduler.cpp` (battle-stall's scheduler
copy) and `timing/live_probe.h`, linked as `ps2EntryRunner.vulkan-timing.exe` (`build_timing.py`).

* Vblank debt: each vblank was due one period of host time after the previous one's deadline,
  so while the game ran slower than real time the missed periods piled up and were replayed
  later at up to ~200 vblanks/s, a fast-forward of game time (idle skip made it much faster). A
  vblank more than two periods late now times the next one from now (`PS2X_VBLANK_MAX_DEBT`,
  `0` = old catch-up). Idle skip is back on; EE timer batching stays off. Same field speed as
  the vudim build (23.4 against 23.8 vblanks/s); the guest vblank rate no longer exceeds the
  frame rate.
* Probe: the file is also rechecked every half second of host time, and by a watcher thread
  when no guest code runs for a second, so a frozen game can still be probed. New rule
  `now <items>` logs once when the file is saved (absolute addresses only). The `every` rule
  counts `g_ps2xFrameNo`, which only advances on `sceGsPutDispEnv`/`sceGsSwapDBuff*` calls and
  can stop while the game keeps drawing.
* Not yet known whether this ends the sound-driver freeze: a 40-minute walking soak in town with
  both old shortcuts on did not freeze.

### Busy-scene speed-up: GS front thread (gsfront build)

`run-gsfront-test.cmd` is the timing build with `gsfront/PS2_MEMORY.cpp` (the fast build's plus a
`GsFront` class) and `gsfront/ps2_runtime_fusion.cpp` (timing's, with the GIF arbiter's packet
function routed through it), linked as `ps2EntryRunner.vulkan-gsfront.exe` (`build_gsfront.py`).

* In busy field views the VU1 worker thread is the limit (100% busy). About a fifth of its time
  went to turning GIF packets into GS draws. The worker now copies those packets, and the VSync
  marks, flip-history snapshots and HLE GS register writes between them, into one FIFO, staged
  and handed over once per worker job. One more thread ("gsfront") runs them in the same order.
  Every EE-side sync waits for both threads, so the game sees the same GS state as before.
* Field bench (SA_01_U, back to back): 24.1 -> 30.6, 28.1 -> 34.9 and, against its own off
  switch, 27.8 -> 35.4 guest vblanks/s (about +25%). The new thread is about 30% busy.
  `PS2X_GSFRONT=0` turns it off; `PS2X_GSFRONT_AHEAD` (default 1) is how many VSync marks may
  wait in the FIFO. The run log has a `[gsfront]` line every 10 s.

### Faster translated VU1 code (vu1v2 build)

`run-vu1v2-test.cmd` is the gsfront build with VU1 programs from a reworked translator:
`vu1v2/aot_gen.cpp` (from `vu1/aot_gen.cpp`) and `vu1v2/vu1_aot_rt.h` (from `vu1/vu1_aot_rt.h`,
new helpers added, nothing existing changed), linked as `ps2EntryRunner.vulkan-vu1v2.exe`
(`build_vu1v2.py`). The generated programs are game-derived and stay out of the repo; regenerate
them with `stage.cmd s5` (also builds a replay exe and compares it with the old programs).

* The cycle budget was checked before every instruction pair. It is now checked only where it can
  matter (entry, after store commits and XGKICKs, loop heads, every 64 cycles), with the bound for
  the whole stretch; handing back to the interpreter early is always exact.
* The cycle counter lives in a local per chunk; simple lower ops and the FMAC fast path are
  inlined instead of called.
* Inlined lower ops pick their case at compile time (`if constexpr`, the case copied from
  `lower()`); inlining the whole switch and letting the optimiser prune it made the programs
  file take ~50 minutes to compile, now ~2 minutes.
* Offline replays (Domremy, sky pan, collapse, battle): identical results, 1.43-1.49x faster.
  In game, `PS2X_VU1_AOT_VERIFY` checked 201,833 + 153,419 runs against the interpreter: 0 mismatches.
* Field bench against gsfront (busy machine, noisy): 16.5 -> 20.0, 27.3 -> 31.5, 26.4 -> 24.2
  guest vblanks/s (median); VU1 time per run 65 -> 36, 41 -> 26, 46 -> 32 us (about 30% less).
  `PS2X_VU1_AOT=0` turns translation off.

### Sound activity log (audiodiag build)

`run-audiodiag-test.cmd` is the vu1v2 build with `audiodiag/iop_spu2.h` (the audio build's plus
`patch_diag.py`) compiled into `iop_memory.obj` and `iop_emulator.obj`, linked as
`ps2EntryRunner.vulkan-audiodiag.exe` (`build_audiodiag.py`). Sound output is unchanged.

* Made after the sound went silent a few minutes into a vu1v2 session while the game kept running.
  The `[audio]` lines showed the output path was fine (buffer ~120 ms, no underruns), so the
  game's own sound had stopped; nothing logged showed when or why.
* With `PS2X_AUDIO_STATS=1` (set by the launcher) the run log gets a `[spu2]` line every 2 s of
  game sound: `kon` notes started per core, `voices` most voices sounding at once, `peak` loudest
  voice sample / mix before the core 0 and master volumes / final output, `adma0`/`adma1`
  streamed sound data per core (KB queued / played / pending, `drops` = queue full), the master,
  core 0 and input volume registers. No notes = the sound driver stopped; notes but no level =
  silent voices; level before the master volume only = a volume problem.
* First result: in a later session the sound driver stopped starting and releasing notes
  (`kon 0/0` for minutes) while 17 voices kept looping their samples (a short section repeating,
  output clipping), until a battle victory restarted the music.

### Sound driver timer (sndtimer build, test)

`run-sndtimer-test.cmd` is the audiodiag build with `sndtimer/iop_timrman.cpp`,
`iop_intrman.cpp`, `iop_emulator.cpp` and `iop_call_diag.h` (ps2xIOP copies plus
`patch_sndtimer.py`), linked as `ps2EntryRunner.vulkan-sndtimer.exe` (`build_sndtimer.py`).

* The sound driver steps its music from an IOP hardware timer (timer 2, ~780 calls/s). A timer
  callback gets 100,000 instructions; when it ran out (or yielded), its leftover `v0` was taken
  as the next compare value, and a 0 stopped the timer for good: notes hang, then silence.
  Now such a timer keeps running with its compare value (`PS2X_IOP_TIMER_KEEP=0` = old;
  `PS2X_IOP_TIMER_BUDGET` sets the budget). Not yet confirmed as the cause.
* Run log: `[iop-timer] 10s: fires ... running ... compare ... unfinished N` per 10 s of IOP
  time, `[iop-timer] ... did not return` / `... stopped: handler ...` when it happens, and
  `[iop-intr]` for interrupt handlers that did not return.
* Battle with no characters (seen in the audiodiag build): the battle sat at phase 1, step 3
  (`battle+0x28/0x2a`), which waits for every party actor to leave state 2 (`actor+0xb8`). All
  four were in state 2, substep 0 (`actor+0xb9`), which waits for the actor's resource slots
  (`actor+0x584..0x586`) to be flagged loaded (bit 5 of `battle+0x40c4 + slot*24`) before it
  creates the model (BATTLE.BIN code at `0x6ac028`). So the models never finished loading.

### Flip-wait idle skip and faster EE timer update (idle2 / eetimer2 builds)

`run-idle2-test.cmd` is the sndtimer build plus `idle2_main.obj`; `run-eetimer2-test.cmd` adds
this folder's `PS2_MEMORY.obj` on top (`ps2EntryRunner.vulkan-idle2.exe` /
`ps2EntryRunner.vulkan-eetimer2.exe`, `build_idle2.py` / `build_eetimer2.py`).

* idle2 (`idle2/patch_idle2.py` writes `idle2_main.cpp` from the generated, game-derived
  `sub_00409CC0_0x409cc0.cpp`, which stays out of the repo): the frame loop waits twice for
  the next vblank. The first wait (0x40A21C) already had idle skip. The second (0x40A2D0..0x40A2E4)
  spins until the vblank handler 0x2202F0 clears "flip pending" (bit 4 of gp-0x7DC8). Each pass
  credited 32 EE cycles and ran the EE timers and the IOP, about a quarter of the game thread.
  The copy credits 16384 cycles per pass (`PS2X_SHC_IDLE_SKIP2=<n>`, `0` = off). A game
  override puts it in all 416 function-table slots of 0x409CC0..0x40A33C. Vblanks stay paced to
  real time (`EeScheduler::processDueDeadlines`).
* eetimer2 (`eetimer2/patch_eetimer2.py` on the gsfront `PS2_MEMORY.cpp`): `advanceEeTimers`
  (~10% of the game thread) keeps a pointer to the GIF_STAT register instead of a hash lookup
  each call. Timers on BUSCLK, /16 and /256 count with a shift instead of 128-bit
  multiply/divide. Counts, remainders and interrupts are unchanged (`test_ticks.py`: 900,000
  random cases match). `PS2X_EE_TIMER_FAST=0` = old code.
* Field bench (3 interleaved rounds, Southampton, field vblank/s median): both on 35.5 / 33.0 /
  35.9, timer update only 22.3 / 30.0 / 29.9, both off 30.4 / 20.2 / 29.4. Title/loading
  screens ~50 vs ~47. Sound production rate is not lower with the change. The timer update
  alone shows no clear gain in this noise.

### Sound tick fix (tickbudget build)

`run-tickbudget-test.cmd` is the eetimer2 build with `tickbudget/iop_timrman.cpp` (the sndtimer
copy plus `patch_tickbudget.py`), linked as `ps2EntryRunner.vulkan-tickbudget.exe`.

* In-game freeze (eetimer2 build, in battle): SDRV_IOP.IRX's timer 5 handler 0x8DF48 (sets a
  busy flag, runs the sequencer 0x81CDC, returns the next interval) began using up its
  100,000-instruction allowance on every call. The call is restarted from the top at each fire, so
  it never finished: ~350 restarts/s, the game thread starved (0.15 vblank/s). With the
  old handling the same overrun left the timer a garbage or zero interval, a likely cause of the
  earlier stuck/silent music.
* Timer callbacks now get 20,000,000 instructions (`PS2X_IOP_TIMER_BUDGET=100000` = old), and
  any callback over 100,000 is logged as `[iop-timer] long handler #N ... finished after N
  instructions`. If such a tick still never finishes, the `did not return` lines show it.
  In game (2026-12-05) three long ticks finished at 103,000-115,000 instructions, with no freeze.

### Attack-stall recovery with an attached effect (fusion558 build)

`run-fusion558-test.cmd` is the tickbudget build with `PS2_RUNTIME_FUSION.obj` from
`fusion558/patch_fusion558.py` (gsfront's `ps2_runtime_fusion.cpp`), linked as
`ps2EntryRunner.vulkan-fusion558.exe`.

* Stuck battle (Yuri's Fusion, command 0x5C): phase 5 step 5, attacker in state 14 sub-state 2,
  3 of 4 hits (`+0x3C6`/`+0x3C4`), last-hit event missing, model back to `idla`. The existing
  recovery refused because `actor+0x558` (head of the actor's effect list: prev `+0x38`, next
  `+0x3C`, owner `+0x48`, type `+0x4C`) held one item, type 20, owned by the attacker.
* The recovery now also accepts a list of only the attacker's own type-20 items
  (`PS2X_SHC_ATTACK_RECOVERY_LIST=0` = list must be empty). Replay of the in-game RAM snapshot
  (`PS2X_SHC_FUSION_REPLAY=<capture>.ram`): old build stalled for all 240 frames; this one
  recovers at frame 30, the attacker returns at 60, and the battle moves on to phase 20.

### Spell stall fix (spellstall build)

`run-spellstall-test.cmd` is the fusion558 build with `PS2_RUNTIME_FUSION.obj` from
`spellstall/patch_spellstall.py` (on the fusion558 copy), linked as `ps2EntryRunner.vulkan-spellstall.exe`.

* Stuck battle after an enemy petrify spell (command 0x1A8): the same lost last-hit event
  (2 of 3 hits), model idle, empty effect list, but attack flags `actor+0x3C0` = 0x61, and the
  recovery wanted exactly 0x60. It now also accepts 0x61 (`PS2X_SHC_ATTACK_RECOVERY_SPELL=0` = off).
* Replays: the petrify snapshot (stalled for 240 frames on fusion558) recovers at frame 30 and
  reaches phase 20; the Fusion snapshot still recovers the same way.

### Pipelined GS drawing (gsasync2 build, test)

`run-gsasync2-test.cmd` is the spellstall build with `gsasync2/GS_FRONTEND.cpp` (built by
`gsasync2/build_front.cmd`) instead of the mtvu GS frontend, linked as `ps2EntryRunner.vulkan-gsasync2.exe`
(`build_gsasync2.py`).

* Field profile of the spellstall build: the game thread waited about a third of its time on the
  VU1 worker, the worker on the GS front thread, and that thread on a full GS queue. The GS thread
  was busy all the time: drawing its own share of each run of draws (~33%), waiting for the draw
  helpers to finish theirs (~16%) and for GPU sprites (~16%), while the 8 helpers were ~62% idle.
* The frontend is the asynchronous one from the 2026-12-03 battle experiment (claude-gsfast): runs
  of draws go to 32 row strips that any helper draws, and the GS thread moves on, waiting only when
  a later command reads or writes VRAM that a queued draw touches. `patch_gsasync2.py` makes its
  strips follow the rasteriser's band height (4 rows since the gsraster build; it assumed 16, which
  gave a wrong picture with the newer rasteriser).
* Offline (`verify.sh`, gsbench with the mtvu and the new frontend): the same VRAM hash on all
  16 saved GS captures plus the field and title captures at 1, 3 and 8 helpers, GPU and CPU-only
  (72 of 72). Field capture replay about 10-20% faster.
* Field bench (SA_01_U, interleaved with `PS2X_GS_ASYNC=0`, busy machine): 25.8 vs 20.2,
  32.9 vs 32.7, 35.5 vs 31.8 guest vblanks/s.
* `PS2X_GS_ASYNC=0` (launcher `--gs-sync`) is the old synchronous path.

`fast/ps2_pad.cpp` and `pad_script.h` (`build_padscript.py`) add `PS2X_PAD_SCRIPT=<file>`, scripted
pad presses for unattended benchmarks; they do nothing unless that variable is set.
The launcher's own `[launcher] gs_queue=512` line is from the shared launcher; the run log's
`[gs-queue]` line shows the forced value. Zone logging is off in this launcher (`PS2X_ZONE_LOG=1`).

### Graveyard freeze fix (gyentry build, test)

Entering the Graveyard froze the game: the main program calls `0x4ecd30` in the FIELD overlay
(JALR from `0x2237f8`), and PS2Recomp had folded that function into `0x4ecbd0` (it follows the jump
stub at `0x4ecd10`), so it had no entry and the main thread stopped
(`[guest-branch:missing-target] ... target=0x4ecd30`). Same kind of bug as the lantern freeze.
`game-code-patches/gy-entry` regenerates the overlay with that entry (`FIELD.toml` = lantern-entry's
plus `ovl_entry_004ECD30`; `build.cmd`, then `build.py`) and links the gsasync2 build with the new bank
table and `0x4ecbd0` unit as `ps2EntryRunner.vulkan-gyentry.exe` (`run-gyentry-test.cmd`, which also
takes `--gs-sync`). Only those two generated files change.

### Graveyard intro fix (gyseam build, test)

After the freeze fix, entering the Graveyard (`GY_00_D`) from AZ played the short intro and then
sent Yuri straight back to AZ. The exit zone in front of the spawn point (z from -92.7 to -83.0)
fires once the 2 s fade-in ends, and by then Yuri should have walked out of it (he spawns at
(0, -84.1) and walks +z). In the port every step was undone: the object mover `0x511560` found no
floor at the new position and restored the old one (`0x5121b8`).

Yuri's yaw is 3.14159203, just under pi, so his first step moves x from 0 to -5.1e-8. The floor
triangles meet on the line x = 0. The point-in-triangle test `0x505850` compares, for each edge,
the atan2 angle of the edge with the angle from the edge's end vertex to the point (wrapped into
(-pi, pi]) and rejects the point if the difference is below 0. For a point 5e-8 from a shared
edge the difference is about -1e-6 for both triangles, so neither claims it. With x86 rounding the
floor grid also picks the x >= 0 cell (`x + 100` rounds to exactly 100), and with PS2-style
round-toward-zero the x < 0 triangle still fails by a few float steps. So copying the PS2's rounding
mode alone does not fix it.

`game-code-patches/gy-seam` (`seam_patch.py`, `build.py`) lets the three edge checks pass down to
-1e-5 rad (`c.lt.s` at `0x505a08`, `0x505ac8`, `0x505b88`). It links the gyentry build with the patched
`unity_818` as `ps2EntryRunner.vulkan-gyseam.exe` (`run-gyseam-test.cmd`; `--no-seam` or
`PS2X_GY_SEAM=0` turns it off). Offline, on a RAM snapshot taken in the Graveyard, the floor lookup
`0x5052e0` and the wall probe `0x505f50` now find floor at Yuri's step and at every x from -1e-5 to
0. Results on a 0.5-unit grid around the spawn point are unchanged. In game, Yuri walks in and the
Graveyard can be played through.

### Faster GS triangle drawing (titlesimd build, test)

`run-titlesimd-test.cmd` is the gyseam build with `titlesimd/GS_CPU_BACKEND.cpp` (the gstitle
rasteriser plus the two changes below), linked as `ps2EntryRunner.vulkan-titlesimd.exe`. Build
order: `titletri/build_bench.cmd` (source from `patch_titletri.py`) and `build_titletri.py`, then
`titlesimd/build_bench.cmd` (`patch_titlesimd.py` adds `simd_tri.inc`) and `build_titlesimd.py`
(which also writes the launcher).

* Title screen profile (gyseam build, ~25 guest vblanks/s): the 8 GS helper threads were busy all
  the time filling triangles, about 90 CPU cycles per pixel and ~3.9M pixels per picture. Most of
  it is the rotating emblem layers: large alpha-blended triangles with 4-bit palette-in-alpha
  (T4HH) textures.
* titletri: T4HH and T4HL textures get their own sampler in the fast rasteriser instead of the
  generic out-of-line `SampleTexture`, and `clampU8` is inlined (MSVC kept it out of line).
  `PS2X_GS_T4_FAST=0` sends T4 textures back to `SampleTexture`. About 10% on its own.
* titlesimd: `drawTriangleFast` fills 8 neighbouring pixels of a row at a time with AVX2. That
  covers the edge test, depth test, colour and texture interpolation, point and bilinear sampling
  for every texture kind except the generic one, texture function, fog, alpha test with every fail
  mode, destination alpha test, blending, frame mask and 24-bit targets. The arithmetic is the same
  and in the same order (no FMA, same float to integer conversions, exact rounding in the bilinear
  filter), so the pixels are bit-identical. It runs only in parallel draw runs. A triangle it does
  not cover is drawn by the old loop: frame and Z buffer in the same pages, a texture in pages the
  same draw writes, or a buffer that would wrap past the end of VRAM. `PS2X_GS_SIMD_TRI=0`
  (launcher `--no-simd`) turns it off. `PS2X_GS_SIMD_STATS=1` prints how many triangles took it
  and describes the first ones that did not.
* Offline (`verify.sh`, gsbench with the titletri and titlesimd backends): the same VRAM hash on all
  16 saved GS captures plus the field and title captures, at 1, 3 and 8 helpers, GPU and CPU-only
  (72 of 72). Every triangle of the title and field captures takes the new path. Title capture
  replay 1.9 s -> 0.8 s.
* Title bench (bench card, `title_bench.sh`, 30-50 s after Start, interleaved): 48.2 and 48.6
  guest vblanks/s vs 28.5 and 29.2 with `PS2X_GS_SIMD_TRI=0`. Again on a quiet machine with the
  playable launcher's GS settings (`PS2X_GS_VULKAN_BATCH=0`, `PS2X_GS_SMALL_RUN_PIXELS=2048`): 52.2
  and 56.0 vs 31.7 and 33.6.
* Field (SA_01_U, quiet machine, same settings): no change (41.8 and 37.3 vs 39.9 and 41.2). An
  earlier field gain measured with another program running was noise. In the field the VU1 worker
  is the limit, not the GS helpers.
* The title is now limited by the GS thread (waiting for GPU sprites and the helpers, image
  uploads, the vsync snapshot); the helpers are about 80% idle.

### Speed pack (speedpack build, test)

`run-speedpack-test.cmd` is the titlesimd build plus six changes, each built in its own folder
(and as its own test exe with its own launcher, `run-<name>-test.cmd`) and linked together by
`speedpack/build_speedpack.py`. All six give the same results as before; each has an off switch,
and `--all-off` turns all six off (= the titlesimd build).

Where the time goes in the field (SA_01_U, profile of the last 40 s of the bench): the VIF1/VU1
worker (MTVU) is busy about 94% of the time and is the limit. The game thread waits for it (VSync
mark backpressure) and the GS thread is half idle. In the worker, the translated VU1 programs took
about 61%, VIF1 UNPACK about 20% and the XGKICK transfer to the GS about 10%.

* vifbulk (`PS2X_VIF_BULK`): a VIF1 UNPACK command with CL >= WL is unpacked in one pass by a
  loop made for its format (V1..V4 x 32/16/8 bits, V4-5), ROW mode (none, OFFSET, DIFFERENCE)
  and whether the write mask applies. The old loop worked out every vector's address with two
  divisions, re-read it and branched on format, mask and mode per vector. Lane rules unchanged
  (V1 broadcasts, V2/V3 keep the lanes they do not write, ROW is added to all 4 lanes, masked
  lanes take ROW/COL or keep their value). `PS2X_VIF_BULK_CHECK=1` (launcher `--check`) runs both
  loops, the new one on a copy of VU1 memory and ROW, and compares: about 6 million commands from
  boot through the title, a save load and the field, 0 differences. Unpacking went from about 20%
  to about 9% of the worker.
* kickbulk (`PS2X_VU1_KICK_BULK`): while a translated VU1 program runs, the XGKICK transfer catches
  up in runs of qwords inside a GIFtag body instead of one VU cycle at a time (every qword still
  lands on the same cycle; tags, errors and the end of the transfer go through the old code).
  `kickbulk/build_replay.cmd` and `compare_kick.py` replay the Domremy and battle VU1 captures
  with the old and new core: identical records, cycles, GIF checksum and machine state, 2-5%
  faster replays.
* dmapool (`PS2X_DMA_POOL`): the byte buffers that carry DMA data from the game thread to the
  worker are reused instead of being allocated and freed for each transfer (large blocks came
  from the OS each time: a page fault per 4 KB on the game thread). Game-thread memcpy time in
  the field bench: 10.1% -> 3.7% of its samples.
* ioptrim (`PS2X_IOP_TRIM`): the IOP interpreter skips per-instruction work that had nothing to
  do: the import-stub lookup only runs on `jr ra`, the DMA hand-over only when a DMA start or
  cancel is waiting, the guest-callback queue only when its first entry is due, and instruction
  fetch reads IOP RAM directly. Same instructions in the same order. In the field those four
  functions took 18.7% of the game thread; with the trim they are gone and the game thread waits
  for the VU1 worker 24% of the time instead of 9%. The worker is the limit there, so the frame
  rate does not change on its own (38.1 and 38.3 vs 40.0 and 40.4, within the bench noise); the
  headroom matters where the game thread is the limit.
* vsyncsnap (`PS2X_GS_SNAP_SLOTS`, `PS2X_GS_SNAP_PAR`): the VBlank VRAM snapshot that the window
  shows goes into one of three buffers, so the GS thread never waits while the window thread
  converts the previous frame, and the 4 MB copy is split over the thread pool. On the title,
  snapshots went from 17-20% to 4-6% of the GS thread. With `PS2X_GS_PARSTATS=1` the `[gs:par]`
  line adds `snap=count/copy ms/lock ms`.
* t4upload (`PS2X_GS_UPLOAD_SIMD`): T4HL/T4HH/T8H texture uploads (the title re-uploads about
  0.5 MB of T4HH per frame) write 8 pixels at a time with AVX2 masked loads/stores (in PSMCT32
  pages the 8 pixels of an 8-aligned group of a row are 8 words of one block). `verify.sh`: same
  VRAM on all 16 saved GS captures plus the field and title captures at 1, 3 and 8 helpers, GPU
  and CPU-only (72 of 72). Title capture replay 0.68 s -> 0.61 s.

Bench (quiet machine, the playable launcher's GS settings, 3 interleaved rounds against
`--all-off`): field 43.5, 39.0 and 39.6 guest vblanks/s vs 38.2, 33.8 and 38.1 (about +11%); title
at the 60 cap both ways (58.1, 57.8, 55.5 vs 59.5, 56.3, 57.9). The field is still limited by the
VU1 worker (about 92% busy), now mostly the translated VU1 programs (about 65% of it).

### IOP fast path (iopfast build, test)

`run-iopfast-test.cmd` is the speedpack build with a faster IOP (sound CPU) interpreter. In a
52-minute play session on the speedpack build the game thread, not the VU1 worker, was the busiest
thread (83% busy), and the IOP interpreter running the sound driver (about 5.5 million
instructions/s) was its largest single cost: about 35% of its samples in `executeInstruction`,
`step` and `runCpu`.

`runCpu` now runs batches of plain instructions (ALU, multiply/divide, branches and jumps, loads
and stores to IOP RAM) through one inline loop: the instruction is read straight from RAM, the
registers, load delay slot and branch delay slot are handled exactly as in `executeInstruction`,
and stores mark the RAM bytes as owned as before. Anything else ends the batch and goes through
the old `step()`: `jr ra` (the import stubs), COP0, syscall/break, overflow, misaligned or non-RAM
addresses, reserved opcodes, a pending interrupt, the return sentinels, a waiting DMA start. A
batch also stops exactly at the cycle where the old loop would hand out a DMA interrupt or a guest
callback, so instruction counts, cycle counts and event order are unchanged. The `ostringstream`
error path moved out of `step()`, so its stack frame is smaller.

* `PS2X_IOP_FAST=0` (launcher `--no-fast`): old loop (= speedpack build).
* `PS2X_IOP_FAST_CHECK=1` (launcher `--check`): every fast instruction also runs through the old
  `executeInstruction` from the same state and registers, RAM and ownership bytes are compared.
  Boot, title, save load and field: 235 million instructions, 0 differences.

Bench (3 interleaved rounds against `--no-fast`): in the field the IOP interpreter went from
about 12.4% to 7.5% of the game thread's samples for the same instructions; the field frame rate is
unchanged (33.4, 33.7, 33.7 vs 35.5, 32.0, 33.1 mean; the field is limited by the VU1 worker).
The gain shows where the game thread is the limit (busy scenes in normal play).

### Lighter game thread (gtlite build, test)

`run-gtlite-test.cmd` is the iopfast build plus two small savings on the game thread, found in the
profile of a 52-minute play session (together about 2.8% of the game thread there):

* `PS2X_SPU2_LOCK_SKIP`: `IopEmulator::runEeCycles` runs at every EE checkpoint (a few dozen EE
  cycles) and took the SPU2 mutex, which the audio thread also takes, just to add the cycles to the
  48 kHz accumulator. A frame is only due every 6144 EE cycles and the accumulator is only used on
  the game thread, so the mutex is now taken only when a frame is due (then the old
  `advanceEeCycles` runs). Same frames at the same points. `=0` takes the mutex every time again.
* `PS2X_PROBE_STAT_MS` (default 250): the live probe read `probe.txt`'s timestamp, a file system
  call, at every guest frame; now at most every 250 ms. Rules, pokes and per-frame output are
  unchanged; an edited `probe.txt` is picked up within a quarter second. `=0` = every frame again.

`--no-lite` turns both off (= the iopfast build). Field bench profile (2 rounds against
`--no-lite`): probe timestamp reads 458 and 169 game-thread samples -> 41 and 37, SPU2 lock 250
and 382 -> 27 and 0 (about 2% of the game thread). The field frame rate is limited by the VU1
worker and does not change.

### Town freeze fix (thunkfix build, test)

Walking around a town froze the picture (black screen, music stopped) while the game kept running
at 60 vblanks/s: the main program called `0x513600` in the FIELD overlay through a vtable (JALR from
`0x409f44`) and the port had no code entry there (`[guest-branch:missing-target] ...
target=0x513600`), so the main thread stopped. `0x513600` is a C++ "this" adjustor thunk
(`j 0x512580` with `a0 -= 0x14` in the delay slot) placed after the end of `0x513550`; PS2Recomp
only sees it as unreachable bytes of that function. Its twin at `0x5135f0` had an entry.

`game-code-patches/thunk-entry/find_thunks.py` scans PS2Recomp's FIELD output for such thunks
(a `j` with `addiu $a0, $a0, imm` in its delay slot, after a nop or a delay slot, so only reachable
through a vtable) that have no entry: 58 (57 with `a0 -= 0x24` in the field object classes from
`0x482610` to `0x4ecd20`, and `0x513600`); 3 more are reached by fall-through and need none. All 58
get an entry (`FIELD.toml` = gy-entry's plus `ovl_entry_<addr>` for each; `build.cmd`, then
`build.py`). Compared with gy-entry's output each of the 58 functions only gains one `case` and one
label, plus the bank table; `build.py` compiles the 42 unity units that hold them and links them over
the gtlite build as `ps2EntryRunner.vulkan-thunkfix.exe` (`run-thunkfix-test.cmd`, same options as
`run-gtlite-test.cmd`).

### Missing-entry scans and the 0x290f70 fix (entryfix build, test)

The Graveyard, lantern and town freezes were all calls through a pointer to code the port had no
entry for. `ovlscan/ovlscan.py` (FIELD, BATTLE, OPENING) and `ovlscan/mainscan.py` (the main
program) look for more: every address something points at (JAL targets and lui/addiu constants in
main and overlay code, 32-bit words in main and overlay data, static ctors; the sources
`C:/shc/scripts/ovlentries.py` uses) that sits right after an unconditional jump (`j`, `jr`, `b`)
and its delay slot, so it is only reachable through that pointer, and that the generated code has
no entry for (no function start, no entry `case`, no resolved jump-table `case`, no ZMAIN entry).
`ovlentries.py` only accepted addresses after `jr ra`, which is how the thunks were missed.

Results: on gy-entry's FIELD output the scan finds 60 (the 58 thunk-entry addresses and 2 more);
with the thunk fix FIELD, BATTLE and OPENING have no real gaps left (the remaining hits are main
program pointers into the other overlay at the same addresses, which are entries there). In the main
program the hits are jump-table cases of the printf-style library code, nop padding, and one real
gap: FIELD code at `0x4d56e0` passes `0x290f70`/`0x290fc0` as constructor/destructor (3 objects of
0x18 bytes) to an array-construct helper, which calls `0x290f70` through a pointer. `0x290f70` is a
function right after the adjustor thunk at `0x290f60`; PS2Recomp folded it into `sub_00290F60`.

`game-code-patches/main-entry` regenerates the main program from `main_overlay_entries.toml` plus
`ovlcall_00290F70@0x00290F70` and rebuilds the ZMAIN supplement bank (main functions that gained
entries, consulted when the main table has no entry) with its 236 functions plus `sub_00290F60`.
Built the same way without the new function, the bank is byte-identical to the stock ZMAIN bank;
the new `sub_00290F60` differs from the stock one only by the `0x290f70` entry case and label.
`build_mainentry.py` compiles the bank's unity unit and the new function and links them over the
thunkfix build as `ps2EntryRunner.vulkan-entryfix.exe` (`run-entryfix-test.cmd`).

### Controller stick: diagonals now run (stickfix build, test)

On a controller the character only ran with the left stick pushed straight up, down, left or right;
a full diagonal push walked. PC sticks report a round range: at a full diagonal push each axis reads
about 0.71, so the pad bytes were about 37/218, while a DualShock 2 gives close to 0/255 on both axes
in its corners, and the game decides walk or run from the axis values. `stickfix/patch_stickfix.py`
changes the pad backend the builds link (claude-padscript's `ps2_pad.cpp`): both sticks are mapped
from the round range onto the square one radially (direction kept, the larger axis gets the full
push distance), and converted to bytes with rounding so a full push reaches 0 and 255. Straight
pushes are unchanged (full left/up now give 0 instead of 1). `build_stickfix.py` links it over the
entryfix build as `ps2EntryRunner.vulkan-stickfix.exe` (`run-stickfix-test.cmd`).

### Controller vibration (rumble build, test)

The game drives the DualShock 2 motors through `scePadSetActAlign` and `scePadSetActDirect`, and the
port reports a pad with both motors, but both calls were empty stubs, so nothing vibrated.
`rumble/patch_rumble.py` makes a copy of the runtime's `Kernel/Stubs/Pad.cpp` where SetActAlign
stores the 6-byte actuator map and SetActDirect maps the game's bytes through it (small motor on/off,
large motor 0-255, port 0). `rumble/rumble_xinput.cpp` sends them to the first XInput controller
(large motor to the low-frequency motor, small to the high-frequency one), loading XInput on first
use; raylib's desktop backend has no vibration. A watcher thread turns the motors off while the game
is not reading the pad (freeze, exit) and back on when reads resume. Controllers that are not XInput
(a DualShock 4/5 without a translation layer such as Steam Input) get no vibration.
`build_rumble.py` links both objects ahead of `ps2_runtime.lib` over the stickfix build as
`ps2EntryRunner.vulkan-rumble.exe` (`run-rumble-test.cmd`). Field speed is unchanged (4 alternating
rounds against stickfix).

### Disc changes (discswap build, test)

The executable and the FIELD, BATTLE and OPENING overlays are byte-identical on both discs; only
`SYSTEM.CNF`, `PKFINFO.TBL` and `LSD.PKB` differ. The game tells the discs apart by the volume descriptor
(sector 16: the state machine at `0x228880` reads the volume set number, 0 on disc 1 and 1 on disc 2;
`SSHSys::DiskChange` at `0x3eea10` records the wanted disc). The port used one disc image and folder
for the whole run, so the game could never see disc 2.

* `discswap/discswap_win.cpp`: Ctrl+F7 in the game window asks for the other disc;
  `PS2X_DISC_SWAP_FILE=<file>` asks for the disc number written to the file, `force <n>` changes at
  once (unattended tests); `PS2X_START_DISC=2` starts on disc 2.
* `discswap/patch_discswap.py`, `CD.cpp`: the change is applied on the game thread, at the next
  `sceCdInit`/`Read`/`SearchFile`/`Status`/`DiskReady` or pad read (every frame; in town the game
  made no EE CD calls, so a change waiting only for those never happened). It points the CD image
  and folder at the other disc and clears the cached file-to-sector table, which would otherwise keep
  serving disc 1's `SYSTEM.CNF`. Disc 2 is the disc 1 paths with `Disc 1` -> `Disc 2` and
  `disc1` -> `disc2`, or `PS2X_CD_IMAGE_2` / `PS2X_CD_ROOT_2`.
* Ctrl+F7 is only taken while the game asks for a disc: its disc state word (`0x43FC68`, gp-0x7D88)
  is 0 through boot, save load and field play, and `SSHSys::DiskChange` sets it to 3. Otherwise the
  request is ignored with a log line. Changing discs under a running game makes it read the wrong
  sectors, as on a PS2: its file table (`PKFINFO.TBL`) holds disc 1 positions, which differ on disc 2.
  A forced change on the title screen made the save load jump into an overlay that was never loaded.
* `iop_cdvd.cpp` (IOP CD module): it opened the image once and kept the handle; it now reopens it
  when the path changes.

Checked on the bench save: started on disc 2, the game boots, loads the save and plays in the field;
a request outside a disc prompt is ignored and play continues; with the disc state set to 3 through
the live probe, the request changes to disc 2 at once and the field keeps running. At the story's own
disc prompt the game stayed on the screen; see the disctray build. `build_discswap.py` links over the rumble build as
`ps2EntryRunner.vulkan-discswap2.exe` (`run-discswap2-test.cmd`).

### Vibration on PlayStation pads (dsrumble build, test)

The rumble build only drives XInput pads. A DualShock 4 or DualSense without Steam Input or a
translation driver is a plain HID game controller (DirectInput), so it never vibrated: the run log
showed the game's vibration calls but no XInput pad. `dsrumble/rumble_pad.cpp` replaces
`rumble/rumble_xinput.cpp` (same two entry points): an XInput pad is used if there is one, else a
Sony pad found through SetupAPI/HID (vendor 054C; DualShock 4 05C4/09CC/0BA0, DualSense 0CE6/0DF2)
gets its own output report, laid out as in SDL's HIDAPI drivers: DualShock 4 USB report 0x05
(flags 0x01, rumble only, so the light bar is left alone), DualSense USB report 0x02. Bluetooth
reports (0x11 / 0x31 with CRC32) are only sent with `PS2X_PAD_RUMBLE_BT=1`: they switch the pad to
its extended input reports, which the standard Windows driver the port reads does not understand,
so the buttons would stop working. Writes run on a sender thread, so a slow HID write never holds
the game thread; the pad is looked for only once the game asks for vibration, then every 2 s.

`dsrumble/rumble_test.cpp` (`build_test.cmd`, `rumble-test.exe` in the game folder) runs the same
code without the game: both motors, the strong one, the weak one, then off. Played with a
DualShock 4 on USB: vibration works. `build_dsrumble.py` links over the discswap2 build as
`ps2EntryRunner.vulkan-dsrumble.exe` (`run-dsrumble-test.cmd`).

### Battles with no characters (cdseek build, test)

Now and then a battle started with only the arena: camera circling, music playing, no
characters, no menu. Probed live in such a battle. The party actors waited for their models
(battle resource slots still "requested"), and the main program's file loader had sent the
first model (`/BTLDATA/CHR/007.BCM`) to the IOP file module FIO.IRX but never got a reply.
FIO's own state, read from IOP memory, was "seek issued, waiting for the seek callback"
(substate 47) with no callback pending.

Cause: FIO calls `sceCdSeek` and only afterwards stores substate 47. Its CD callback stores 2
("seek done"). The port finishes CD commands at once and ran the callback 128 IOP cycles later.
When a slice end, the sound driver's timer handler or another callback fell between the call and
FIO's store, the callback ran first and FIO overwrote "done" with "waiting", so FIO and every
later file load waited forever. FIO's watchdog does not catch this case. On a PS2 a seek takes
milliseconds, so the callback always comes after the store. Writing 2 into FIO's substate in
the stuck game brought the characters and the battle menu back at once.

Fix (`cdseek/patch_cdseek.py`, applied to the IOP emulator sources the current build uses): a
cdvdman completion callback is held until the IOP thread that issued the command has run 256
more instructions of its own, or about 27 ms of IOP time have passed (for a thread that blocks
until the callback). The first few holds are logged as `[iop-cd] completion callback ... held`;
they are normal, since FIO's callback is held on most reads. `PS2X_IOP_CD_GATE=0` gives the old
behaviour. Bench boot and field: loads fine, field speed unchanged (about 40 vblank/s).
`build_cdseek.py` links over the dsrumble build as `ps2EntryRunner.vulkan-cdseek.exe`
(`run-cdseek-test.cmd`).

### Lighter GS thread for battles and towns (gsbattle build, test)

Battle profile (user play, cdseek's parent build): the VU1 worker waits on the GS packet thread,
which waits on a full GS backend queue, and the GS backend thread is almost never idle. The GS
thread is the battle limit, as in towns. About 29% of its time is spent waiting at fences for the draw
helpers (texture uploads over pages that queued draws still read; the earlier fence experiments
got nothing there), 13% waiting for GPU sprites, 8% loading CLUTs, 7% freeing finished command
batches and about 8% working out each draw's VRAM page footprint. In the offline battle replay
another 14% went to palette-format (T8H) texture uploads while the helpers sat idle.

Five exact changes (`gsbattle/`):

* `patch_reap.py` (frontend): finished command batches go to a small "reaper" thread to be
  freed, instead of the GS thread freeing every command's buffers after the batch-end fence.
  `PS2X_GS_REAP=0` frees them on the GS thread again.
* `patch_foot.py` (frontend): a draw's page footprint and "samples its own target" test depend
  only on its GSContext and PRIM.TME, so the last result is reused while those bytes are
  unchanged. `PS2X_GS_FOOT_CACHE=0` recomputes them for every draw.
* `patch_clut.py` (CPU backend): the clutfast CLUT load (CSM1 entry addresses computed once per
  CBP), re-applied on the current backend. `PS2X_GS_CLUT_FAST=0` gives the old CLUT load.
* `patch_clut.py` also lowers the size from which T8H/T4HL/T4HH uploads are written by several
  threads (whole rows each, as for the title screen) from 65536 to 16384 pixels (timed
  65536/16384/4096/1024). `PS2X_GS_UPLOAD_PAR_MIN=65536` gives the old size.
* `patch_clut.py` also makes the CPU helpers draw sprites under 65536 pixels instead of the GPU
  (gsraster's `PS2X_GS_GPU_MIN_PIXELS`, default was 0): the GS thread waits for every GPU sprite.
  Timed 0 to 400000; 65536 was best. `PS2X_GS_GPU_MIN_PIXELS=0` sends every sprite to the GPU.

`verify.sh` replays all GS captures with the live pair and the new pair: 72/72 identical VRAM.
Offline replay time, 6 interleaved rounds, all five on vs all off: battle captures -16% and
-9%, field capture -14% (mean; single runs vary by about 10%). In game the field is limited
by VU1, not the GS, and stays the same (51.1/52.1 vs 51.6/52.0 vblank/s, order alternated). The
bench saves have no random battles and their town (ND_00_U) already runs at 60, so battles and
busy towns still need a real play test. `build_objs.cmd` then `build_gsbattle.cmd` link over the
cdseek build as `ps2EntryRunner.vulkan-gsbattle.exe` (`run-gsbattle-test.cmd`, `--gs-old` turns
all five off).

Tried and dropped (no gain beyond noise): waking the helpers only when one sleeps (they
usually sleep), smaller helper runs (`PS2X_GS_RUN_MAX` 8-64 instead of 256), GPU sprite
batching (the playable launchers set `PS2X_GS_VULKAN_BATCH=0`; batches of 32 made no
difference since sprites rarely come back to back), and a fresh PGO profile for the game exe
(the one in use dates from 2026-11-29; the instrumented exe runs about 10x slower in game scenes,
the training run never reached the field, and the field result was inside the noise).
Bounds on the VU1 translated code (field limit): no FMAC flag work at all would be only
1.18-1.22x faster on the replays, so exact flag elimination is not worth its risk.

### Lighter game thread for battles (heapfast build, test)

User play profile of the gsbattle build (32 minutes: battles, towns, in-game cutscenes), set
against the frame rate in the same run log:

* Battles (about 50 vblank/s, 43-58): the game thread is the limit now (83% busy). The GS
  thread and the VU1 worker are not full. Biggest game-thread items: the IOP sound driver's
  timer callbacks in the IOP interpreter (13.5%), freeing game memory (`guestFree`, 7.8%),
  EE timer updates (6%) and SPU2 mixing (5%).
* Battle start and end: short dips to 23-28 vblank/s where the GS thread draws effects that
  read their own render target by itself (the shatter transition, a full-screen sprite effect).
* In-game cutscenes and the busiest areas (41-47 vblank/s): the VU1 worker is 85-93% busy, the
  same limit as the field.

`guestFree` found the block by walking the whole block list (over 12,000 blocks in a field run)
and then walked it again to merge free neighbours. The list is sorted by address and always
fully merged, so `heapfast/patch_heap.py` finds the block by binary search (falling back to the
walk on a miss) and merges only the freed block's two neighbours. Same block list after every
call, so the game gets the same addresses. Allocation erased the chosen free block and inserted
its pieces (two shifts of the whole list tail); the block now becomes the first piece in place
and only the others are inserted. Checked mode (`PS2X_GUEST_HEAP_FAST=2`: the old full merge after
each free, the old insert on a copy for each allocation): field 16384 frees and 8192 allocations,
town 8192 of each, 0 mismatches.

`heapfast/patch_timer.py` (memory code): `advanceEeTimers` runs at every recompiled checkpoint and
asked two option switches each time through function-local statics (1.1% of the game thread in
battles). Each switch is now read once, on first use as before, into a plain global.
`PS2X_EE_TIMER_FLAG_CACHE=0` asks the old functions every time.

Town profiles (bench town at 60 vblank/s, 2 alternating pairs): the switch functions are gone from
the game thread (0.8-0.9% before) and its busy share was 63%/57% new vs 66%/58% old. The town
uses little heap, so the heap change shows only in battles, which the bench saves cannot reach.
Field (VU1-bound) unchanged within noise. `build_heapfast.cmd` links over the gsbattle build as
`ps2EntryRunner.vulkan-heapfast.exe` (`run-heapfast-test.cmd`, `--heap-old` = both changes off).

Tried and dropped: the battle start/end dips. A frontend test that sends own-target draws to the
helpers when their read texels and written pixels provably do not overlap (`ownsplit`) found no
such draw in any capture: the only own-target draws captured are 128x128 in-place copies the CPU
backend already splits, and no capture holds the shatter transition or the after-battle effect,
so the change could not be checked and was not kept. Also looked at: the IOP sound driver (the
fast interpreter is already tight; more needs a block cache or JIT), SPU2 mixing (plain per-voice
work), the DMA chain copy (real data for the VU1 worker) and the per-function trace check
(`PS2_FUNCTION_LOG_TRACKER` in the game objects, shared logging header).

### Reused GIF packet buffers (gifpool build, test)

In the play profile's cutscene stretch the VU1 worker spent about 3% of its time in the Windows
heap for the GIF arbiter: every GIF packet was copied into a new buffer that was freed right
after it was processed. `gifpool/patch_gifpool.py` builds the runtime's `ps2_gif_arbiter.cpp`
with a small per-thread free list (at most 64 buffers of up to 1 MB) and links it ahead of
`ps2_runtime.lib`. Same packets, same bytes, same order; the class layout is unchanged. Field
profiles, 3 alternating pairs: the arbiter's heap time on the VU1 worker fell from 3.1% to 0.4%
(286/274/265 samples to 32/44/36). In the field the VU1 worker is the limit, so this is worth
about 2-3%, below the run-to-run noise of the field bench that day (33-41 vblank/s).
`build_gifpool.cmd` links over the heapfast build as `ps2EntryRunner.vulkan-gifpool.exe`
(`run-gifpool-test.cmd`, `--no-pool` = old buffers).

### Battle-start shatter on the GS helpers (shardsplit build, test)

The gifpool play session still dipped to 20-36 vblank/s for a few seconds at battle start, with the
GS thread busy in the serial sprite and triangle path. Six F9 captures taken during the shatter
show why. The screen breaks into about 2000 small textured triangles per frame. They draw into
the frame buffer at page 0 and read the saved screen at page 336, declared as a 1024x1024 16-bit
texture. That declared texture is 256 pages, so it runs past the end of VRAM and wraps onto the
frame buffer. Every piece therefore counted as "samples its own render target" and the GS thread
drew all of them itself. The pieces only use texels of the saved screen (rows below 448, pages
336-447), so nothing they read is written.

`shardsplit/patch_shard.py` changes only draws that fail the coarse own-target test. For those, it
computes the texture pages the draw's vertices can reach: the UV (or S/Q, T/Q) bounding box
widened by 2 texels, then clamp, region clamp or in-range repeat. This applies only to 32, 24 and
16-bit textures without mipmapping. If those pages miss every page the draw writes, the helpers
draw it with that footprint and later draws fence against it as usual. Anything else stays on the
GS thread.

Offline replays (gsbench, 5 passes) of the two captures with the shatter, old → new: 118 → 74 ms
and 134 → 79 ms per replay. The other four shatter captures, an older battle capture, the field
capture and the title capture are unchanged. All nine end with the same VRAM hash as the old
frontend.

About 2100 own-target draws per frame remain serial in these battles. They are tiny particles that
read the alpha byte of the frame they draw into (T8H texture at page 0), a real overlap.

`build_shard.cmd` links over the gifpool build as `ps2EntryRunner.vulkan-shard.exe`
(`run-shard-test.cmd`, `--no-shard` = old path). `build_objs.cmd` builds the offline bench
`gsbench-shard.exe`. `PS2X_GS_PARSTATS=1` adds `ownShard=<count>`. `PS2X_GS_SHARDDEBUG=1` prints the
first 16 draws still drawn serially.

### Sound driver channel scans skip idle channels (iopscan build, test)

In battles the game thread is the limit. About 26% of it goes to the IOP interpreter's fast path,
almost all of it in the sound driver's timer ticks. A debug build counts IOP instructions by
address (`iophist/`, `PS2X_IOP_PCHIST=1`). It shows that about a third of all IOP instructions are
two loops in the game's sound driver (SDRV_IOP.IRX at 0x80400, loops at 0x82e4c and 0x82f14). Each
one walks all 128 channels and calls a one-bit test for each, and very few bits are set. That is
19 instructions per idle channel.

`iopscan/patch_scan.py` handles the top of either loop in the fast path. It first checks the loop
and the bit-test function word by word, reading the relocated mask address and call target from
the code. Then it moves the channel counter straight to the next set bit, or out of the loop when
there is none. The registers are left exactly as the skipped iterations would leave them. The
skipped instructions are still counted (19 each) in the IOP instruction and cycle totals, so
emulated IOP time and the timing of DMA interrupts and callbacks do not change. A skip is only
taken when it fits in the fast path's budget, which already stops before any due event.

Check mode (`PS2X_IOP_SCAN_SKIP=2`) predicts every skip and compares the channel counter and
instruction count when the real loop gets there. Result: 65536 predictions, 0 mismatches.
Predictions with a DMA interrupt or callback serviced in between are not compared, because the
handler's instructions are in the same count.

Field bench, about 5 minutes each, profiled, same exe: IOP fast-path samples on the game thread
fell from 15576 to 12430 (−20%), and game-thread busy went from 62% to 59%. Field speed is
unchanged (48.1 vs 47.8 vblank/s) because the field is VU1-bound.

Battle bench from a subway save (SU_07_U), 40 s of the first random battle per run:

| Run | Skip | Battle vblank/s (mean) | IOP fast path, game thread |
|---|---|---|---|
| 1 | on | 50.0 | 11.4% |
| 2 | off | 40.8 | 11.0% |
| 3 | on | 45.5 | 9.5% |
| 4 | off | 45.5 | 9.4% |

Each run meets a different encounter. In these battles the IOP is only about 10% of the game
thread, against 26% in the play profile's battles, and no difference shows within the run-to-run
noise.

`build_iopscan.cmd` links over the shard build as `ps2EntryRunner.vulkan-iopscan.exe`
(`run-iopscan-test.cmd`, `--no-scan` = every channel).

### EE timer batching back on (timerbatch launcher, test)

EE timer batching (fast build, `PS2X_EE_TIMER_BATCH`) adds up timer cycles and applies them when
the next timer interrupt is due or the game touches a timer register, instead of at every
checkpoint. It was turned off on 2026-12-04 only as a suspect for two stalls. Both were later
traced to other causes and fixed:

* the battle with no characters: the CD seek callback race (cdseek build);
* the field freeze polling the sound driver's queue: the sound driver tick running past its
  instruction budget (tickbudget build).

The idle skip, the other suspect, has been back on since then. Batching never was.

In bench battles (subway save) with batching off, `advanceEeTimers` was 7.3% of the game thread and
the game thread was 83% busy. With batching on, a debug counter showed one flush per about 370
checkpoints. `advanceEeTimers` fell to 1.5% and the game thread to 70% busy, with 25% of it now
waiting for the VU1 worker. That battle is no longer limited by the game thread. Battle speed
depends on the encounter (40-50 vblank/s across runs), so no single fps figure is given.

`timerbatch/make_launcher.py` writes `run-timerbatch-test.cmd` from `run-iopscan-test.cmd`. It uses
the same exe and only drops `PS2X_EE_TIMER_BATCH=0`. `--no-batch` turns batching off again.

### Smoothed game clock catch-up (rtsmooth build, test)

The user played with batching on and saw no stalls. Battles in that session ran at 56-60 vblank/s,
against about 50 before. The user did report short, random stutters, after which:

* the judgement ring hand jumped past the ring;
* battle motion lurched;
* a menu cursor shot down;
* the music went from slow to fast.

Timer 0 drives the game's software clock. Since 2026-12-03 each emulated cycle counts k times for
Timer 0, where k = host time / emulated time over the last 100 ms (1-6), and each window's k was
applied as measured to the next 100 ms. With `PS2X_EE_TIMER_DEBUG=1`, a bench battle showed k
swinging between 1.5 and 3.3 from one window to the next, with 28 values above 2. In the field it
stays at about 1.0. So in battle the game clock ran in spurts, and after a one-off hiccup it raced
for 100 ms.

`rtsmooth/patch_rt.py` makes k a running average instead: each window moves it 1/4 of the way to
the measurement (`PS2X_EE_TIMER_RT_SMOOTH`, default 2 = 1/4). The long-run level is the same. In
the same bench battle k now steps smoothly, for example 2.03, 1.94, 1.94, 1.87, 2.03, 1.93. A
sustained slowdown is still caught up within about half a second.

`build_rtsmooth.cmd` links over the iopscan build as `ps2EntryRunner.vulkan-rtsmooth.exe`.
`run-rtsmooth-test.cmd` is `run-timerbatch-test.cmd` with this exe; `--no-smooth` = old pacing.

### Faster in-game menu (menusprite build, test)

The user's last play profile had a 10-20 s stretch at about 18 fps with the GS thread busy. The run
log shows `PAUSE 1` / `PAUSE 0` from the sound driver around it: it was the in-game menu (Triangle),
and its music ran at about 0.3 speed (the audio stretch slowing down with the game). The bench
reproduces it from the subway save: field 59 fps, menu 11-13 fps.

A menu capture (`PS2X_GSDUMP_HISTORY=2` with `PS2X_GSDUMP_AT_FLIP`, which only fires while the flip
history is on) shows what one menu frame draws:

* several full-screen passes for the background effect: CT24 copies, untextured fills, and palette
  sprites (T8H and T4HH) that read the frame buffer's alpha byte at half size with bilinear
  filtering;
* about 170 small elements, each as "upload a small texture into the frame buffer's alpha byte,
  upload a CLUT, draw one sprite from it". The next upload overwrites the same texture, so the GS
  thread waits for the draw helpers before every upload (about 350 waits per frame).

Two exact changes:

* `menusprite/patch_sprite.py` (CPU backend, `PS2X_GS_SPRITE_TAB`): for fst sprites,
  `fastras::drawSpriteFast` computed the texel columns, rows and bilinear weights again for every
  pixel (a float division, two float-fixed-float round trips, floor, four wrap calls and four
  swizzled row lookups). Each of these depends only on the pixel's column or only on its row, so
  they now come from tables made once per draw, with the same expressions. Texel reads keep their
  order and skips, so a serial draw's texture page cache sees the same lookups.
* `menusprite/patch_steal.py` (GS frontend, `PS2X_GS_FENCE_STEAL`): when the GS thread has to wait
  for the helpers, it first draws the row strips no helper has picked up yet, claiming each one the
  way a helper does. Each strip is still drawn by one thread, its runs in posting order, with a
  texture page cache invalidated before every run.

`menusprite/verify.sh` replays all 20 GS captures (battle, field, title and menu) with the live
pair and the new one at 8/3/1 workers, GPU and CPU: 80 of 80 identical VRAM, for the sprite tables
alone and for both changes together. Offline, one menu frame took 0.110-0.123 s with the live pair
and 0.091-0.098 s with the sprite tables (both changes: 0.093 s).

In game (bench, subway save, menu open, `uploads_per_s` over the last minute of each run):

| Build | Menu fps |
|---|---|
| rtsmooth (old), two runs | 12-24 |
| menusprite, both changes, two runs | 57-60 |
| menusprite, `PS2X_GS_FENCE_STEAL=0` (tables only) | 57-60 |
| menusprite, `PS2X_GS_SPRITE_TAB=0` (GS thread help only) | 40-51 |

The sprite tables do most of it. In game they gain far more than offline, probably because the
per-pixel float work competed with the game, VU1 and GS threads for the same cores. A screenshot
confirmed the menu was open in the new build. The same tables also cover the serial CT24 sprite
draws that held the GS thread in the user's slow stretch.

`build_objs.cmd` and `build_front.cmd` compile the backend and frontend and link the offline
benches; `build_menusprite.cmd` links over the rtsmooth build as
`ps2EntryRunner.vulkan-menusprite.exe`. `run-menusprite-test.cmd` is `run-rtsmooth-test.cmd` with
this exe; `--menu-old` turns both changes off.

### Screen kept up in busy menus (present build, test)

The user found the save-point menu still rough with the menusprite build: about 12 fps while
scrolling. The bench reproduces it with the user's latest save (a dungeon save point, Triangle, then
scrolling): 9-13 frames per second on screen. The subway menu from the older bench save did not show
it.

The GS thread was busy in that menu, but the game still drew about 45 frames per second. Most of
them never reached the screen. A profile showed the main thread spending 89% of its time in
`GS::latchHostPresentationFrame`, waiting for the GS state lock (`m_stateMutex`). The thread that
feeds the GS holds that lock for a whole GIF packet. When the GS thread's command queue is full, it
sleeps inside `GSThreadedBackend::push` still holding it: 8.4 s of every 10 s in that menu. The
screen only got the lock in the short gaps between packets.

`present/patch_present.py` (GS frontend, `PS2X_PRESENT_NOWAIT`):

* Every state lock in the frontend goes through a small guard that counts the thread's lock depth.
* A thread that sleeps in `push()` or `drain()` while holding the lock sets a generation counter to
  odd for the duration of the sleep.
* The presentation thread tries the lock. If the lock is busy and the counter is odd, the holder is
  asleep, and no one can change the GS state until it wakes. The presentation thread then reads the
  display request without the lock, and uses it only if the counter did not move meanwhile.
* While the presentation thread waits, other threads hold off taking the lock for up to 2 ms.
  Without this, a thread that takes and drops the lock in a loop starved it, and one bench run
  showed no frames at all.
* The debugger's present event, which also needed the lock, is recorded at the next free lock (only
  the latest one is kept).

Bench (user's dungeon save, save-point menu while scrolling, `uploads_per_s`):

| Build | Menu fps on screen |
|---|---|
| present, `PS2X_PRESENT_NOWAIT=0` (old) | 9-13 |
| present, two runs | 27-40 |

About a quarter of those uploads repeat the previous buffer. Counted as buffer switches, the screen
showed about 27 new frames per second, against about 11 before. Title and field stayed at 57-59.
`present/verify.sh` replays the 20 GS captures plus a capture of this menu: 88 of 88 identical VRAM
(rendering is unchanged).

`build_front.cmd` compiles the frontend and links the offline bench. `build_present.cmd` links
`ps2EntryRunner.vulkan-present.exe` over the menusprite build. `run-present-test.cmd` is
`run-menusprite-test.cmd` with this exe; `--present-old` turns the change off.

A tried and dropped idea (no gain offline): drawing tiny draws on the GS thread itself so that the
next texture upload needs no fence. It removed 90% of the fences, but drawing those sprites serially
cost as much as the fences saved.

### Lighter game code (nolog build, test)

A battle profile of the game thread showed 3.4% in `ps2_log::fn_trace_enabled` and 1.1% in
`ps2_log::log_entry`. The build compiles the recompiled game code with `AGRESSIVE_LOGS=1`, so every
recompiled function runs `PS_LOG_ENTRY`: `log_entry` on entry and `log_exit` on exit. Each checks
`fn_trace_enabled()`, the `PS2X_FNTRACE=1` switch for per-call tracing. That check is a
function-local static behind a thread-safe init guard, and it was not inlined. It ran twice for
every game function call, even with tracing off.

`nolog/nolog.h` is forced in after the precompiled header when compiling the game code. It
redefines `PS_LOG_ENTRY` to only call the diagnostic hook `ps2_log::g_ps2xFnEntryHook` when one is
installed, so the trace tools (`trace/`) still work. Per-call `PS2X_FNTRACE` tracing is no longer
compiled into this build. `ps2_log.h` is unchanged.

`gen.py` takes the 929 unity files linked into the menusprite build (the three that later builds
replaced, 101, 613 and 644, were rebuilt from the same newer sources). It compiles them with the
original flags plus `/FI nolog.h`. The only runner sources newer than the linked objects are in those
three files, and no header changed since. The big functions compiled on their own are left as
they were. `build_nolog.cmd` compiles (about 25 minutes with `/MP8`; `/MP16` ran out of compiler
heap) and links `ps2EntryRunner.vulkan-nolog2.exe` over the present build.

Only the 877 stock units are swapped. The 52 units that earlier fixes rebuilt from their own patched
sources (`thunk-entry` with the FIELD entry table, `main-entry`, `battle-assist`, `shatter`, `gy-seam`,
`blessed-light-fix`, `soul-charge`, `battle-rng` and the two newer units) are linked exactly as before,
with the old checks. The first nolog build swapped those too, which dropped their fixes: the user
froze in the dark area after the lantern (`[guest-branch:missing-target] ... target=0x514320`, the
entry the FIELD table adds). `run-nolog-test.cmd` in the game folder now forwards to
`run-nolog2-test.cmd`.

Bench (subway save, walk until a battle, battle part of each run, `uploads_per_s`):

| Build | Battle fps |
|---|---|
| present, two runs | 40.5, 41.5 |
| first nolog build (all 929 units), two runs | 44.5, 45.1 |

The nolog2 build has not been benched yet. It should be close, since 52 units keep the checks. Field
and title stayed at 58-60 in both. `run-nolog2-test.cmd` is `run-present-test.cmd` with this exe.
The change is compiled in, so there is no switch: `run-present-test.cmd` is the same build with the
checks.

### Dark-area battles and no catch-up after slowdowns (darkbat build, test)

The user's battles after the lantern ran at 12-17 fps, with the music at about a quarter speed. The
VU1 worker was 100% busy, with `[vu1] ... untranslated 01e8=7482ms` per 10 s: these battles run
`0x01e8` programs that differ from every translated one (the dark field's program, added in the
vudim build, is another one), so they ran in the interpreter. `run-nolog2-dump-test.cmd` saved
them (`PS2X_VU1_AOT_DUMP`, `vu1-aot-darkbattle.bin`, three programs).

`vu1-aot-missing.bin` and `vu1-aot-dim.bin`, two of the inputs of the existing 17 programs, are gone,
so the program file is not regenerated. `darkbat/build_darkbat.cmd` translates only the new dump
with vu1v2's `aot_gen.exe`, and `merge.py` appends the three programs to vu1v2's `s5.cpp` unchanged:
the new code goes in `namespace darkbat`, and its table rows follow the 17 old ones. None of the new
hashes matches an old program. `build_darkbat.py` links the nolog2 build with it as
`ps2EntryRunner.vulkan-darkbat.exe`. A bench boot reports `20 built in` and the field runs as before.
The dark-area battle itself is not benched (no bench save there).

The user also did not like how the game races ahead after a slowdown. That is Timer 0 paced to real
time (up to 6 times fast while the emulator is slow, `PS2X_EE_TIMER_REALTIME`): the game clock makes
up the lost time once the frame rate recovers. `run-darkbat-test.cmd` turns it off by default
(`PS2X_EE_TIMER_REALTIME=0`), so a slow stretch plays slower and nothing speeds up afterwards.
`--catchup` turns it back on. The generated programs are game-derived and stay out of the repo.

### Steadier music in slow scenes (smooth build, test)

With the darkbat build the user found busy scenes still slow down, and the speed and music still
lurch. The play log shows why: the VU1 worker is 85-100% busy in those scenes (all programs
translated now), so the game runs at 20-60 vblanks per second, changing within seconds. With
Timer 0's catch-up off, that is plain slow motion, but the music follows it through the audio
stretcher. The stretcher set its tempo on every host pull (about 10 ms) from the production rate
averaged over 0.25 s, braked hard when under 60% of its 150 ms buffer was left, and snapped back to
exactly 1 when the rate passed 0.98.

`smoothaudio/patch_smooth.py` (`audio_stretch.h`, `PS2X_AUDIO_SMOOTH`). Once the game falls clearly
behind (wanted tempo under 0.9, as before):

* the rate is averaged over 1.5 s (`PS2X_AUDIO_SMOOTH_SEC`);
* the wanted tempo is that rate times the buffer level (fill / target, 0.8 to 1.5), so the buffer
  stays near the target;
* the tempo moves towards it by at most 0.5 per second (`PS2X_AUDIO_SMOOTH_SLEW`), down and up;
* the target is 250 ms instead of 150, with an overflow limit of 4 targets instead of 2.5;
* the hard brake only acts under 30% of the target;
* once the game keeps up again, extra buffered sound plays up to 4% fast (same pitch) until the
  buffer is back near the target, so the sound does not stay behind the picture.

When the game keeps up the output is still the input sample for sample.

`iop_spu2.h` (and so the stretcher) is compiled into both `iop_emulator.obj` and `iop_memory.obj`,
and the linker kept `iop_memory.obj`'s copy. The first smooth build only rebuilt the emulator
object and so still ran the old code. `build_smooth.py` builds both from the same tree
(`iop_memory.cpp` is identical to ioptrim's, and the headers only add methods).

Offline (`build_test.cmd`, the audio build's test plus a battle-like swing between 0.5 and 0.9 speed
and a slow stretch followed by full speed; tempo change summed per second of real time):

| Case | Old | Smooth |
|---|---|---|
| swing 0.5/0.9 | 3.32 | 0.37 |
| third speed | 1.63 | 0.55 |
| half speed | 1.65 | 0.38 |
| hitches | 2.01 | 0.52 |
| slow, then full | 0.39 | 0.21 |

All cases pass: full speed exact, no underruns, no clicks. In the bench battle (subway save,
catch-up off, `PS2X_AUDIO_STATS=1`) the 2 s tempo averages changed by 0.037 per report instead of
0.073, and never went under 0.82 (old: 0.57). There were no underruns or skips, with the buffer at
240 ms.

`run-smooth-test.cmd` is `run-darkbat-test.cmd` with `ps2EntryRunner.vulkan-smooth.exe`;
`--audio-old` turns the change off.

A tried and dropped idea (`claude-pace`, not linked): easing the game's own speed by pacing guest
vblanks to a target rate. The target dropped at once and recovered by a few vblanks per second. It
did not make the bench battle steadier (the game's speed changes within every second), and its
first version held the battle at about 33 vblanks per second where the game managed about 50.

### Every game frame on screen, evenly (steady build, test)

After the smooth build, the user asked for the slow parts to be as steady as possible. The
profile of their play session showed the busy scenes are VU1-bound: in the slowest 10 s
stretches the VU1 worker was busy about 97% of the time, 55% of it in one translated program, and
the game thread waited 60% of the time. An offline bound on the translator (VU1 replay with the
FMAC flags and exact path skipped, `EXP_CHEAP_FMAC`) was only 1.15-1.38x, so that was set aside.

New per-frame measurements (with `PS2X_FRAME_RATE_LOG`, every 5 s):

* `[flip:src]` (scheduler): a change of DISPFB1/2 at a vblank is a game flip; vblanks per flip,
  speed jerk (mean change of vblanks / host time from one flip to the next) and host jitter (mean
  change of the time between flips).
* `[frame:steady]` (window thread): the same for the flips the window thread shows.

In the bench battle the game itself was steady: every flip exactly 2 vblanks apart, flip timing
within about 5 ms. The window was not. It showed whichever per-vblank VRAM snapshot was newest
when it looked, so about 1 frame in 10 was replaced before it was seen, and shown frame times
varied by 21-32 ms.

`steady/patch_flipq.py` (GS frontend, `PS2X_FLIP_QUEUE`, default on): a snapshot whose display
buffer changed (a flip) is kept until the window thread has shown it. There are 5 slots instead of
3; when all free ones hold waiting flips, the oldest is dropped rather than stalling the GS
thread. `Present()` returns the oldest waiting flip first. `steady/patch_frames.py` (runtime)
latches again while flips wait, one per host frame, and adds the window-side statistics.

Bench battle, first 12 five-second windows after the battle starts:

| | Game frames/s | Frames shown/s | Shown frame timing jitter |
|---|---|---|---|
| Flip queue off | 20.5 | 17.9 | 32 ms |
| Flip queue on | 26.5 | 26.7 | 7.6 ms |

The game also made more frames with the queue on, because the window thread no longer converts
frames it then throws away.

Tried and left off:

* Display pacing (`PS2X_FRAME_PACE=1`, launcher `--pace-display`): hold a frame to show it at
  its vblank time plus a steady delay. Shown timing jitter was 16-24 ms, worse than showing on
  arrival, because the window loop runs at 60 Hz and holding a frame often moves it a whole host
  frame later.
* No vblank debt (`PS2X_VBLANK_MAX_DEBT_US=2000`, scheduler): removed the frames that cover 4 or
  more vblanks, but the battle ran about 20% slower (41 vs 52 vblanks/s) and motion was not
  steadier. The debt limit of 2 periods stays.
* Eased vblank pacing (claude-pace, `PS2X_PACE=1`, now opt-in): no steadier, slower.
* VU1 worker thread priority (`PS2X_MTVU_PRIORITY=2`, `steady/patch_mem.py` on claude-rtsmooth's
  memory code): VU1 time per program run 26.6 -> 25.0 us, within run-to-run noise (22.9 in
  another run), same frame rate. Off by default.

`run-steady-test.cmd` is `run-smooth-test.cmd` with `ps2EntryRunner.vulkan-steady.exe`;
`--flipq-old` turns the queue off. `steady_stats.py` summarises bench logs.

### Leaner VU1 programs (vu1reg build, test)

After the steady build the busy scenes were still VU1-bound, so the translated VU1 code was
reworked once more. A sampling profile of the VU1 worker (`vu1reg/sampler.cpp`, `symprof.py`)
showed no hotspot: the time is spread over the glue around every instruction. Most of it is flag
work. Each FMAC instruction computes MAC and status flags, stages them in a pipeline slot and
commits them four cycles later, but the game's 20 programs read the MAC flags in only 18 places
(FMAND) and never read status or set it (no FSSET).

`vu1reg/xform_flags.py` rewrites the translator's output (`programs.cpp`) after the fact:

* It finds, per program, which MAC and status commits something can still read (backward
  liveness over the nodes and their `goto`/`return` edges; a hand-back to the interpreter counts
  as a read). MAC commits nobody reads are dropped (1593 of 1932). Status commits nobody reads
  keep only the sticky bits (1597), since a later hand-back can see those.
* Where nothing between an FMAC and its commit point can read the result flags, the FMAC uses
  `fmacL`, which stages status and sticky but skips the MAC lanes (1270 of 2028).
* Nodes it cannot follow (flag events inside branch blocks, a state event after an edge) are left
  exactly as they were. Programs with FSSET get no status changes. Any other flag use it does not
  recognise stops the build.

`vu1reg/xform_plain.py` runs MAX, MINI, ITOF, FTOI and ABS on all four lanes with SIMD (406), and
`vu1reg/xform_lower.py` inlines FCEQ, FCAND, FCOR, DIV, MTIR and MFP (288), with each case copied
from `lower()`. `combine.py` keeps the old programs next to the new ones (`PS2X_VU1_REG=0`
selects the old). `build_vu1reg.cmd` builds `ps2EntryRunner.vulkan-vu1reg.exe` and
`run-vu1reg-test.cmd`. The generated programs are game-derived and stay out of the repo.

Checks:

* Offline replays (Domremy, sky pan, collapse, battle, and `p16-battle.bin`, the slow battle
  program spliced into battle records by `splice.py`): identical machine state after every record,
  1.05-1.16x faster.
* Fuzz (`fuzz.cmd 100 8 40`): 320 random programs through the interpreter, the old translation and
  the new one; full state compared at every stop, including MAC and status. 0 differences.
* In game, `PS2X_VU1_AOT_VERIFY` (every run repeated on the interpreter and compared):
  731,290 runs in the bench (field and a battle), 0 mismatches.

In-game A/B (`ab.ps1`, four 150 s bench runs taken alternately; the bench's encounters are random,
so runs are paired by scene):

| | VU1 time per program run | VU1 worker busy | Guest vblanks/s |
|---|---|---|---|
| Field, old programs | 28.5 us | 56% | 58.6 |
| Field, new programs | 23.5 us | 46% | 59.8 |
| With a battle, old programs | 31.6 us | 64% | 54.5 |
| With a battle, new programs | 24.3 us | 51% | 56.9 |

The bench itself is not VU1-bound at this point, so its frame rate barely moves. The time saved
matters in the scenes where the VU1 worker was the limit (busy battles, see the steady build).
An earlier A/B without the inline lower ops measured 23.4 -> 20.7 us per run.

Measured bounds and things tried (offline, on the slow battle program):

* No float normalisation at all: 1.05x. No flag commits at all: 1.10x. FMAC with no checks or
  flags at all: 1.34x. So the rest of the translator overhead is not in any one place.
* Status register kept in a local per chunk (`xform_status.py`, `commitStatusL`): 0.99x, dropped.
  Caching VU registers in locals: the loads it saves are store-forwarded hits, no gain.
* Skipping the exact-result path when inputs are known normal: rejected, because the exact path can
  keep a denormal or overflowed result, so it cannot be proven equal.
* Two VU1 threads (`vu1par/`, study only): would a program run give the same result if it started
  while the previous one was still running? `patch_study.py` (exe `ps2EntryRunner.vulkan-vu1par.exe`,
  `PS2X_VU1_PAR_STUDY=1`) repeats every run on the interpreter from the previous run's starting
  registers and/or with the previous run's memory writes undone. Over 200,000 runs in the bench
  (field and a battle), 93% came out different. Nearly all of them differ through registers the
  previous run left behind (vi3, vi10, vi11 and others; 92% of runs), only 4% through memory.
  The GS packets differed in 45%. The main program (entry 0x1e8) follows itself in 84% of runs
  and carries its state from one run to the next in registers, so the runs form one chain and
  stay on one thread. (`study_main.cpp` does the same offline on a capture file, but the captures
  hold sampled runs, not neighbouring ones; it builds with `vu1reg/build_variant.cmd`.)
* Pending results kept in registers (`xform_regs.py`: each staging slot also in a local, written
  through, commits blend from the local; `--prune` drops entry `case`s no dispatcher return can
  reach; `xform_regs2.py`: only commits in the same node). Replays identical, but by process CPU
  time (`cbench.py`, other jobs were running on the machine) the best of them was 1.02-1.05x,
  within noise. Not built into the game; the `fmacIv`/`fmacLv`/`plainVv`/`blendV` helpers in
  `vu1_aot_rt.h` are only used by these variants.
* Repeating runs (`vu1memo/patch_memo.py`, study only, `PS2X_VU1_MEMO_STUDY=1`): the whole input of
  every run (registers, all of VU1 memory, entry, TOP/ITOP, budget, code) hashed and looked up
  in the previous two frames. In a 240 s bench (field and a battle, 2.7 million runs) 0.2% were
  exact repeats, also when the registers are left out, so replaying saved results is no use.

`tbench.py` times replay exes alternately (min and median over rounds), `vustat.py` summarises
the `[vu1]` lines of a run log (us per run, worker busy), and `ab.ps1` runs the bench alternately
with and without `PS2X_VU1_REG`. `run-vu1reg-test.cmd --vu1-old` uses the old programs.

### Lighter sound CPU returns and import calls (iopret build, test)

`run-iopret-test.cmd` is the vu1reg build with this folder's `iop_emulator.obj`
(`iopret/patch_iopret.py` on smoothaudio's IOP sources, `iopret/build_iopret.cmd`). In the bench
profile of the vu1reg build the game thread spends about 23% of its samples in the IOP (sound CPU)
and 5% in the slow `step()` path, which the fast path hands every `jr ra` to. Three exact changes:

* A `jr ra` whose delay slot is not `addiu zero, zero, n` can never be an import stub
  (`IopImportRegistry::decode()` gives up on it at once), so the fast path now runs it itself
  instead of going through `step()`. Import stubs still go there.
* `step()` decodes import stubs with `decodeImport()`: the same search as `decode()` (back to the
  nearest import table header, then forward over the stubs) on the raw RAM words, not one
  `read32()` call per word.
* `iequals()`, which `dispatchImportInner` uses about 11 times per import call to match library
  names, lowers A-Z itself instead of calling the CRT's `std::tolower` per character. Same
  answers: the program never changes the "C" locale, where `std::tolower` maps only A-Z.

Check run (`PS2X_IOP_FAST_RET=2` and `PS2X_IOP_FAST_CHECK=1`, 240 s bench with a battle): 12.6
million returns taken in the fast path, none an import; 10.5 million import decodes and 117
million name compares equal to the old code; 587 million fast-path instructions equal to
`executeInstruction`. About 60% of all `jr ra` are import stubs (the sound driver calling library
functions), which is why the gain is small.

Bench, 200 s profiled runs alternating with `PS2X_IOP_FAST_RET=0` (`iopret/ab.ps1`, shares of
game-thread samples from `iopret/gtshare.py`): `step()` 5.2% and 5.3% off, 3.5% and 3.4% on; the
IOP as a whole 19.1% and 19.8% off, 19.4% and 18.1% on, within the run-to-run noise. A small
saving, about 1-2% of the game thread. Without the profiler (`gpubench/ab.ps1`, 2 rounds,
`gpubench/battlestat.py`): field 59.9/51.7 vblank/s off against 58.9/58.8 on, battle 56.8/39.2
against 57.5/52.0. Each bench run meets a different random encounter, so battles alone cannot show
a change this small; nothing got slower. `--ret-old` = old behaviour, `--ret-check` = the check
run. (One more profiled `off` run got stuck at the title because the scripted button presses
missed a screen; its rerun played normally.)

Also measured (`gpubench/`, nothing changed):

* The profiler slows the game: profiled bench battles ran at 36-40 vblank/s with the GS thread
  waiting 2.4-3.0 ms per GPU sprite submission; the same build unprofiled at 39-57 vblank/s and
  0.6 ms (1.4 ms in one run). Profiles are good for where the time goes, not for frame rates.
* `gpubench.cpp` times the game's own GPU sprite code (`batched/gpu_replay.cpp`) on synthetic
  sprites: 0.13-0.26 ms per submission fixed, 0.19-0.27 ms for a 512x448 sprite on an idle
  machine, about 0.3-0.4 and 0.4-0.6 ms while a bench run is going.
* All sprites on the CPU helpers (`PS2X_GS_GPU_MIN_PIXELS=1000000`) is clearly worse: the GS
  front thread goes to 82-85% busy, field 53.0/49.7 and battle 39.4/41.4 vblank/s. The default
  (sprites of 65536 pixels and more on the GPU) stays.

### Sound driver loops skip idle voices (iopvoice build, test)

`run-iopvoice-test.cmd` is the iopret build with this folder's `iop_emulator.obj`
(`iopvoice/patch_voice.py` on iopret's IOP sources, `iopvoice/build_iopvoice.cmd`). It extends the
iopscan idea to eight more loops in the sound driver (SDRV_IOP.IRX at 0x80400). A debug count of IOP
instructions by address (`iophist/`) showed them as the next largest items. Each loop tests one
voice, slot or channel per pass, and most are idle:

* Battle: six loops over the 24 voices of a core (0x81880, 0x818f8, 0x81970, 0x819b8: 7
  instructions per idle voice; 0x81a00, 0x81a94: 13, they also read one byte per voice). About 15%
  of the IOP's instructions in a bench battle.
* Field: 0x8a624 over 48 slots of 20 bytes (10 instructions per idle slot) and 0x8a9b8 over 16
  channels (13 per idle channel). About 20% of the field's IOP instructions.

The fast path checks each loop word by word, then runs the idle passes itself. The registers end
exactly as those passes would leave them, and every skipped instruction is still counted in the
IOP instruction and cycle totals, so IOP timing does not change. A skip stops before a busy entry,
at the loop exit, before a read outside IOP RAM, and within the fast path's budget, which already
ends before any due event. Nothing is skipped while a branch or load delay is pending. Loop
0x8a9b8 is only skipped while its extra-mask flag (s4) is clear; when it is set, each channel tests
three more masks and runs normally.

Check mode (`PS2X_IOP_VOICE_SKIP=2`, `--voice-check`) predicts every skip and compares all 32
registers, the pc and the instruction count when the real loop gets there. Two 240 s bench runs
with a battle: 458,752 predictions for the six battle loops, then 1,114,112 with all eight, 0
mismatches. About 0.1% are not compared because a DMA interrupt or callback ran in between.

Bench, 200 s unprofiled runs alternating with `PS2X_IOP_VOICE_SKIP=0` (`iopvoice/ab.ps1`, 2 rounds):

* 12.5-12.9% of all IOP instructions skipped: about 14% in the field and 12.3% in the battle.
* Field: 60.0 vblank/s in all four runs, capped either way.
* Battle: 56.7 and 56.6 vblank/s off, 57.1 and 45.3 on. The 45.3 run met a heavier encounter
  (more GPU sprite submissions), so this is the usual run-to-run noise.

Profiled runs (`iopvoice/abprof.ps1`) put the fast path at 9.2% and 13.7% of game-thread samples
on, against 13.8% and 13.2% off. That is also within the noise. A small exact saving, likely 1-2%
of the game thread. `--voice-old` = every pass runs.

### Faster IOP interpreter loop (iopfast2 build, test)

`run-iopfast2-test.cmd` is the iopvoice build with this folder's `iop_emulator.obj`
(`iopfast2/patch_fast2.py` and `iopfast2/iop_run2.h` on iopvoice's IOP sources,
`iopfast2/build_iopfast2.cmd`). Even with warm caches the IOP fast path costs 15-17 ns per
instruction, in an offline timing of the sound driver's idle voice loop (`iopwarm/`). So the
interpreter loop itself is slow, not only the cache misses between IOP slices.

The old batch loop calls `iopfast::exec` once per instruction. `exec` reads and writes the CPU's
pc, branch-delay and load-delay state in the CPU struct each time. Around it, the loop tests the
pending-interrupt condition and the iopscan/iopvoice hook pages before every instruction.
`iopfast2::runPlain` does the same instruction work with that state in locals for the whole batch.
It stops at the ten loop tops where the scan and voice skips act, using one bit per RAM word, and
hands them to the same skip functions. The interrupt test moves to the batch start. That is exact:
the IOP interrupt status is only ever cleared (by IO register writes, which go to `step()`), its mask
and enable change only in intrman imports (also `step()`), and the loop never writes COP0.

Checks:

* Offline (`iopwarm/make_bench.py`): 40,000 random programs and CPU states, half of them built only
  from fast-path instructions. 2.7 million instructions, 879 hook stops: 0 differences in registers,
  delay state, stop reason, RAM or ownership bytes.
* In game (`PS2X_IOP_FAST2=2`, `--fast2-check`, 240 s bench with a battle): each batch runs in the new
  loop with an undo log of stored words, is rewound, then runs in the old loop, and the two are
  compared. 53 million batches, 539 million instructions, 0 mismatches. The old loop's result is
  kept in this mode.

Speed: the timing mode (`PS2X_IOP_FAST2=3`, `--fast2-time`) alternates the two loops every 65,536
batches in one run and counts TSC ticks per IOP instruction for each. Both see the same scenes and
machine load. 240 s bench: new 55-56 ticks against old 78-79 throughout, field and battle, 1.40x.
Offline on the voice loop it is 1.4-1.6x. Batches are short in game (about 10 instructions: each
import call and hook ends one). With the fast path at about 15% of the busy game thread in bench
profiles, this saves roughly 4% of the game thread. A plain 240 s bench with only the new loop
played normally through a battle: field 59.9, battle 59.5 vblank/s. That is the best battle figure
of tonight's runs, but each run meets a different encounter, so it is not proof on its own.
`--fast2-old` = the old loop.

### Lighter sound mixing: released voices step in one go (spu2silent build, test)

`run-spu2silent-test.cmd` is the iopfast2 build with this folder's `iop_emulator.obj` and
`iop_memory.obj` (`spu2silent/patch_silent.py` on iopfast2's IOP sources,
`spu2silent/build_spu2silent.cmd`). Both objects include `iop_spu2.h` and the linker keeps one copy
of its inline functions (the linked `Spu2::render` came from `iop_memory.obj`). So both are rebuilt
from the patched tree, as the smoothaudio build did. Only member functions are added, so the class
layout does not change.

After its envelope runs out, a voice keeps stepping through sound RAM, so the sound driver still
sees its loop-end flags (ENDX) and can free it. `stepSilent` did this one sample position at a
time, storing and reloading the position on every step. In bench profiles that loop was about half
of `Spu2::render`'s time, and the bench averages about 33 such voices on every 48 kHz sample. The
new `stepSilent` works out how many positions the voice moves and jumps straight to each 28-sample
block boundary. It visits the same blocks in the same order, with the same flag reads, loop-start
and ENDX updates and address changes.

Check mode (`PS2X_SPU2_SILENT=2`, `--silent-check`, 240 s bench with a battle): every call runs both
ways on copies and compares the voice and ENDX. 386 million steps, 0 mismatches. Timing mode
(`PS2X_SPU2_SILENT=3`, `--silent-time`) alternates old and new every 4096 render calls in one run:

* Field: 1,900-2,000 against 2,800-2,900 TSC ticks per rendered frame, 1.45-1.48x.
* Whole run including the battle, where more voices really sound: 3,631 against 4,284, 1.18x.

That saves about 650-900 ticks per frame, roughly 1% of the game thread. `--silent-old` = the old
stepping.

The first version read its mode switch from a function-local static on every step. MSVC guards such
a static with a thread-safe check (a TLS read) on each call, and at about 1.6 million calls a second
that cost 1.2% of the game thread in a profile. The switch is now a static data member read once at
start-up, and iopfast2 keeps its switch in a member the same way. After that rebuild, one check run
with both check modes on: 352 million silent steps and 585 million IOP instructions compared, 0
mismatches.

### One lookup per guest call (onelookup build, test)

`run-onelookup-test.cmd` is the spu2silent build with this folder's `PS2_RUNTIME_FUSION.obj`
(`onelookup/patch_onelookup.py` on steady's `ps2_runtime_fusion.cpp`, compiled with steady's compile
line by `onelookup/build_onelookup.cmd`). That object is not built with /GL, so recompiling it does
not lose profile-guided optimisation.

`dispatchGuestBranch` used to check every call target with `hasFunction()` (the generated function
table, then the loaded overlay banks) and then fetch it with `lookupFunction()`, which records the pc
in the dispatch history and repeats both lookups. A call now looks the target up once. If the
function is there, the call records the pc and calls it: the same function and the same history
entry as before. Jumps and the missing-function path are unchanged.

Check mode (`PS2X_DISPATCH_ONE_LOOKUP=2`, `--lookup-check`, 240 s bench with a battle): both lookups
on every call, compared. 117 million calls (about 500,000 a second), 0 mismatches.

Profiled pair, 200 s each: off, `hasFunction` 1.7% + `lookupFunction` 1.5% + `dispatchGuestBranch`
4.2% of game-thread samples; on, `dispatchGuestBranch` 5.9% (the single lookup is now inside it) and
the other two gone. That is about 1.5% of the game thread. Two unprofiled rounds alternating off and
on: battle 35.5/34.1 vblank/s off, 36.1/34.4 on. All four runs were slow because other jobs were
loading the machine (GPU sprite waits 2.1-3.6 ms instead of the usual 0.6-0.8 ms), and the field
slowdowns appeared with the change both off and on. `--lookup-old` = the double lookup.

### Hot-path settings read once (hotstatic build, test)

`run-hotstatic-test.cmd` is the onelookup build with this folder's `PS2_RUNTIME_FUSION.obj` and
`iop_emulator.obj` (`hotstatic/patch_hot.py` on onelookup's runtime source and spu2silent's IOP
sources, built by `hotstatic/build_hotstatic.cmd`; `iop_spu2.h` is unchanged, so `iop_memory.obj`
stays spu2silent's).

MSVC guards every function-local `static const x = f();` with a thread-safe start-up check (a
thread-local read and a compare) each time the line runs, and a function that only returns such a
static is often not inlined. Several sat on per-call paths:

* the guest-call dispatcher: zone log, battle-exit capture, replay, Graveyard return fix and the live
  probe's file path (inside `live_probe::tick`), on every call;
* `eeCheckpointDue`, on every backward branch in the game code;
* the IOP: `runEeCycles` (two settings, every EE checkpoint), `runCycles`, the scan and voice loop
  skips (every hook hit) and the import-name compare.

Each now goes through `hotCache<Read>()`: the first call runs the old function (the same environment
variable, read at the same moment) and keeps its value in a plain global, and later calls read the
global. The dispatcher also skips `live_probe::tick()` when tick would return at once (no probe file,
or the same frame and not the 4096th call); otherwise tick runs as before, so the probe works
unchanged. Nothing changes these variables at run time (the only runtime `_putenv` is the GS queue
setting).

`PS2X_HOT_STATICS=0` (`--hot-old`): nothing is kept, every call runs the old function. That path adds
a call layer and is slower than the onelookup build, so use it to check behaviour and compare speed
against `run-onelookup-test.cmd`.

Profiled pair, 200 s each, battle reached in both: on, the read functions are gone from the profile
(`dispatchGuestBranch` 6.3%, `runCycles` 1.5%, `runEeCycles` 1.3%, `iequals` 1.1%,
`eeCheckpointDue` 0.3% of game-thread samples). The same functions plus the readers were about 12% in
the onelookup profile and 10.5% here: about 1.5% of the game thread.

### Game code's register helpers inlined (inline build, test)

`run-inline-test.cmd` is the hotstatic build with 847 of the 877 stock game-code unity objects
recompiled with `inline/inline.h` force-included after the precompiled header and `nolog.h`
(`inline/gen.py` writes the compile line from claude-nolog's: same flags, `/MP4`; `compile.cmd`,
then `resume.py` + `compile-rest.cmd`; `build_inline.cmd` links). The 52 patched units stay as linked.

In the very large generated functions MSVC stops inlining the small helpers of
`ps2_runtime_macros.h`, so every `SET_GPR_*` and 64-bit `GPR_*` read paid a call and passed `__m128i`
values through memory (`Ps2SetGprLow64` 2.0%, `Ps2ExtractEpi64` 0.7%, `Ps2ExtractEpi32` 0.3% of the
game thread). `inline.h` defines `__forceinline` copies with the same bodies and points those three
names at them; the register number and lane are constants at every call site, so each folds to a
move or two. The helpers are `static`, one copy per unit, so units compiled with and without the
header link together unchanged.

Not done: the memory helpers (`Ps2FastRead/Write*`). Forcing them inline ran the compiler out of heap
(C1002) on this 7.4 GB machine, and their samples were mostly the memory access itself. The 30
largest units (claude-nolog object over 1 MB, the overlay banks with the biggest functions) needed
over 3 GB of compiler heap each even with the register helpers only, so they keep claude-nolog's
object (`resume.py`, `nolog-units.txt`).

Checks: `inline_test.cpp` (`build_test.cmd`) compares every copy with the original on 4 million
random inputs: 0 mismatches. `replay.ps1` replays every saved Fusion capture
(`PS2X_SHC_FUSION_REPLAY`) with the heaphint build (inlined units) and with `build_hhnolog.cmd`'s test
build (the same build with claude-nolog's units); the heaphint runtime prints a hash of all guest RAM
every replay frame. All 23 captures give identical output: 434 frames with identical RAM in 7
resolving replays. This is compiled in: `run-hotstatic-test.cmd` is the same build without it.

### Shorter guest malloc walk (heaphint build, test)

`run-heaphint-test.cmd` is the inline build with this folder's `PS2_RUNTIME_FUSION.obj`
(`heaphint/patch_hint.py` on hotstatic's runtime source, built by `heaphint/build_heaphint.cmd`).

The game's `malloc` (`allocateGuestBlockLocked`) walked the address-sorted block list from block 0
and took the first free block the request fits in; most of the front of the list is allocated. A
hint now records an index below which no block is free, and the walk starts there, so it meets the
same free blocks in the same order and picks the same block. The hint is reset to 0 whenever the
list is rebuilt or realloc's shrink path changes it, moves to the first free block the walk met
after a malloc, and to the merged block's index after a free. It is held under the heap mutex, like
the list.

Check mode (`PS2X_GUEST_HEAP_HINT=2`, `--hint-check`): every malloc first verifies that no block
below the hint is free. 240 s bench with a battle: 65,536 mallocs, 0 mismatches; late in the run a
malloc skipped about 4,000 allocated blocks and still walked about 9,900. `--hint-old` = walk from
block 0. The same build also prints the replay RAM hash used by the inline check above.

### Sound CPU imports found by library id (libid build, test)

`run-libid-test.cmd` is the heaphint build with this folder's `iop_emulator.obj`
(`libid/patch_libid.py` on hotstatic's IOP sources, built by `libid/build_libid.cmd`).

An IOP import call tried its handlers in a fixed order, testing `iequals(call.library, "sysmem")`,
then `"cdvdman"`, and so on through 19 library names (22 tests). The name is now classified once
per call (ASCII lower case, then a switch on the length and a compare), and each test compares the
id. The names are distinct, so a test is true exactly when the name compare was: the same handler
in the same order.

Check mode (`PS2X_IOP_LIB_ID=2`, `--libid-check`): both, compared at every test. 240 s bench with a
battle: 146.8 million tests, 0 mismatches. `--libid-old` = the name compares.

### Chain DMA copies in contiguous runs (dmarun build, test)

`run-dmarun-test.cmd` is the libid build with this folder's `PS2_MEMORY.obj`
(`dmarun/patch_dmarun.py` on steady's `PS2_MEMORY.cpp`, built by `dmarun/build_dmarun.cmd` with
steady's compile line).

A chain DMA (VIF1/GIF) built the bytes it sends by appending, per tag, the tag's upper 8 bytes (VIF
chains with TTE) and the tag's payload, each with its own vector insert, so one library copy call per
small piece. The payload usually starts right after its tag. The appends now collect a run: a piece
that starts where the run ends extends it, anything else copies the run and starts a new one. The run
is copied right after the tag walk, before anything reads the buffer. Same bytes in the same order.
The per-tag zero-matrix diagnostic switch (a function-local static) now uses the chain's
`lateFillDiag`, the same setting.

Check mode (`PS2X_DMA_RUN=2`, `--dmarun-check`): the buffer is also built piece by piece and compared.
240 s bench with a battle: 32,768 chains, 0 mismatches; 51.0 million pieces copied in 42.2 million
calls (7.3 GB). `--dmarun-old` = one copy per piece.

Profiled pair, 200 s each, battle reached in both (`dmarun/abprof.ps1`: the dmarun build with the
heap hint, library id and DMA runs all on, then all three off; the inlined game code is in both), with
hotstatic's profile for the inlining. Shares of game-thread samples:

* inline: `Ps2SetGprLow64` 1.9% (hotstatic) -> 0.2% (only the 30 units left out still call it),
  `Ps2ExtractEpi64` 0.8% -> 0.0%, `Ps2ExtractEpi32` 0.3% -> 0.1%. Part of that time moves into the
  callers as the inlined moves.
* heaphint: guest `malloc` 1.6% -> 0.7% (`allocateGuestBlockLocked` itself 0.9% -> 0.1%).
* libid: `dispatchImportInner` with its callees 3.9% -> 2.7% (`iequals` 1.0% gone, `classifyLib` 0.3%).
* dmarun: small. The vector inserts 3.7% -> 3.6% with their own share 0.7% -> 0.4%; the copying
  itself (`VCRUNTIME140`'s memcpy, about 4.5%) is the same bytes either way.

Mean guest vblanks per second over each whole profiled run: 58.4 on, 57.8 off (noisy; profiled
runs).

### SPU2 found without a start-up check (spu2ref build, test)

`run-spu2ref-test.cmd` is the dmarun build with this folder's `iop_emulator.obj` and `iop_memory.obj`
(`spu2ref/patch_spu2ref.py` on libid's IOP sources, built by `spu2ref/build_spu2ref.cmd`; both objects
include `iop_spu2.h`, so both are rebuilt).

`spu2()` returned a function-local `static Spu2 instance;`. `Spu2` has a constructor, so every call
passed MSVC's thread-safe start-up check, and `spu2()` runs on every SPU2 register access by the sound
CPU and every EE checkpoint. The first call still builds the object through that static and then keeps
its address in an atomic pointer; later calls load the pointer. Same object.

Also: libid's library-id test kept its check-mode branch and was not inlined into the 22 tests of an
import call. The default mode now compares the id inline; modes 0 and 2 run the old body.

`PS2X_SPU2_REF=0` (`--spu2ref-old`): every call goes through the static (with one more call layer, so
compare speed against `run-dmarun-test.cmd`).

Profiled pair, 200 s each, battle reached in both (`spu2ref/abprof.ps1`): off, the static path
(`spu2Slow`) is 1.5% of game-thread samples; on, it is gone and `runEeCycles`, which now holds the
pointer load, goes from 1.2% to 1.7%: about 1% saved. `dispatchImportInner` and `libIs` were 1.2%
together in the dmarun profile and are 0.7% here.

### Silent sound voices step once per mix call (spu2batch build, test)

`run-spu2batch-test.cmd` is the spu2ref build with this folder's `iop_emulator.obj` and
`iop_memory.obj` (`spu2batch/patch_batch.py` on spu2ref's IOP sources, built by
`spu2batch/build_spu2batch.cmd`; only `iop_spu2.h` changes, and both objects include it).

The SPU2 mixer renders about 2.4 output samples per call and, for every sample, walks the voices: a
Silent voice (envelope at 0, still walking its sample blocks for the loop and end flags) is stepped by
one sample (spu2silent's `stepSilentFast`), the others are mixed. In the bench nearly every voice has
been started and most of them sit Silent, so those per-sample steps were much of the mixer's time.

A Silent voice stays Silent for the whole call (only a key-on, a register write between calls, changes
that), and its step touches only its own position, loop address and ENDX bit; nothing in the call reads
them and SPU2 RAM is not written during a mix. Stepping it by n samples at once ends in the same state
as n single steps (the counter takes all n steps, then the same block walk). So each call now first
steps the voices that are Silent at its start by all its samples, and the per-sample loop walks only
the voices sounding at the start (lowest first, as before). A voice that goes Silent during the call
is stepped per sample from then on, as before. Only with spu2silent's default (`PS2X_SPU2_SILENT=1`).

Check mode (`PS2X_SPU2_BATCH=2`, `--batch-check`): each batched step is also done sample by sample on
a copy and compared. 240 s bench with a battle: 163.6 million batched steps, 0 mismatches.
`--batch-old` = one step per sample.

Profiled pair, 200 s each, battle reached in both (`spu2batch/abprof.ps1`): the mixer with everything
it calls goes from 8.9% (off) to 6.9% (on) of game-thread samples; `stepSilentFast` (1.5%) is replaced
by `batchSilent` (1.1%) and `render` itself drops from 4.7% to 3.1%.

Tried first and dropped (not here): a mask of started voices for the mixer (`claude-spu2live`), with
0 mismatches but no gain, because the Off voices it skipped were few; the cost was the Silent ones.

### Lighter EE scheduler event passes (schedlite build, test)

`run-schedlite-test.cmd` is the spu2batch build with this folder's `EeScheduler.obj`
(`schedlite/patch_schedlite.py` on steady's `EeScheduler.cpp`, compiled with steady's scheduler
compile line by `schedlite/build_schedlite.cmd`).

The scheduler's event pass (`processPendingEvents`) runs whenever a checkpoint finds work: an EE timer
interrupt, a due deadline (vblank start and end, the game's alarms) or a posted event; in the bench
about 200,000 times a second. Each pass took the event lock and built a `std::deque` (which allocates a
small container proxy) to swap the posted events out. `processDueDeadlines` took the lock, read the
host clock and scanned the deadline list even when nothing was due, and moved due deadlines into a new
`std::vector` (a heap allocation).

* `processDueDeadlines` returns at once when `m_nextDeadlineCycle` is set and still ahead of the EE
  cycle. That value is never above the earliest deadline: every addition goes through
  `scheduleEvent` (which recomputes it under the lock), and removals can only raise the earliest
  deadline, so no deadline can be due.
* Due deadlines (usually one or two) go into an 8-entry array on the stack (a vector when more are
  due). Same entries, same sort, same processing.
* `postEvent` counts posted events under the lock, and the pass skips the lock, the deque and the swap
  when nothing was posted since its last swap. A post racing with that check is taken by the next
  pass, as if it had come just after the swap.

Check mode (`PS2X_SCHED_LITE=2`, `--sched-check`): every skip is verified under the lock (no deadline
due, no event queued). 240 s bench with a battle: 49.3 million skips, 0 mismatches. `--sched-old` =
the old paths.

Profiled pair, 200 s each, battle reached in both (`schedlite/abprof.ps1`): `processPendingEvents`
with everything it calls goes from 5.1% (off) to 3.6% (on) of game-thread samples. Most of the rest is
real work on due events.

Whole chain (heaphint to schedlite): `inline/replay.ps1` replays every saved Fusion capture with the
schedlite build and the heaphint build. All 23 give the same results, including the 434 per-frame RAM
hashes of the 7 replays that run to the end. A 400 s plain bench (no check modes) reaches a battle
with no errors and no audio underruns: field 60 fps, battle mostly 57-60.

### Lighter file-module poll (fiopoll build, test)

`run-fiopoll-test.cmd` is the schedlite build with this folder's `iop_emulator.obj`
(`fiopoll/patch_fiopoll.py` on spu2batch's IOP sources, built by `fiopoll/build_fiopoll.cmd`).

The game's file I/O module on the IOP (FIOIRX, "File I/O Library Ver 2.06") has a thread that waits for
commands from its RPC handlers by polling: it sets a 100 us alarm (`USec2SysClock`, `SetAlarm`), sleeps,
is woken by the alarm handler (`iWakeupThread`) and reads its command word. A histogram of IOP program
counters over about 100 s of the bench showed 1,045,327 wakes, of which 1,435 found a command (0.14%). Those
wakes were about 23% of all IOP instructions in the field and 19% in battle, plus four import calls,
an alarm and two thread switches each.

The poll period is the immediate of `addiu v1, zero, 100` at IOP 0x46190, which the loop stores as its
next delay. `PS2X_IOP_FIO_POLL_US` (default 1000) rewrites that immediate in IOP RAM once the module's
code is found there (four words compared, looked for again every 65,536 steps so that a reloaded
module is patched too). The module sets the delay to 0 itself while a command is being worked on, so
reads still run back to back; only the pickup of a new command can wait up to 1 ms instead of 0.1 ms
(about 14 commands a second in the bench). Its watchdog (a 10 ms alarm counter that fires after 15 s
without a poll) is not affected.

This is not exact: IOP timing changes. `--fio-old` (or `PS2X_IOP_FIO_POLL_US=0`) = the game's 100 us.

Two profiled pairs, 200 s each, battle reached in all four (`fiopoll/abprof.ps1`): game-thread busy in
the field 44.0 and 42.4% (on) against 48.2 and 48.6% (off), in battle 72.2 and 73.5% against 77.4 and
76.3%. A 400 s plain bench reaches a battle, plays the opening FMV, and has no errors and no audio
underruns.

### GS packets without an extra copy (gifdirect build, test)

`run-gifdirect-test.cmd` is the fiopoll build with this folder's `ps2_gif_arbiter.obj`
(`gifdirect/patch_gifdirect.py` on gifpool's arbiter source, built by `gifdirect/build_gifdirect.cmd`).

Every PATH1 (VU1 XGKICK) and PATH2 (VIF1 DIRECT/DIRECTHL) packet reaches the GIF arbiter through
`PS2Memory::submitGifPacket` with `drainImmediately` set: `GifArbiter::submit` copied the packet into its
queue and `drain()` ran straight afterwards, sorted the queue and handed each packet to the GS frontend,
which copies it again into its own FIFO. When the queue was empty before such a packet, the drain only
ever saw that one packet, so the first copy was made and dropped for nothing. Now `submit` hands the
caller's bytes on directly in that case (16-byte aligned data only) and the drain that follows finds an
empty queue. Same bytes, same order, same thread. PATH3 packets, which wait in the queue, are copied as
before.

Check mode (`PS2X_GIF_DIRECT=2`): every direct packet must be drained before the next submit on its
thread. 240 s bench with a battle: 7.9 million packets passed on, 0 failures; about 8% arrive unaligned
and are still copied. `--gif-copy` (or `PS2X_GIF_DIRECT=0`) = copy every packet.

Two profiled pairs (`gifdirect/abprof.ps1`): the GIF arbiter (`submit` plus `drain` with what they call)
goes from 5.9 and 5.9% of the VU1 worker's samples (off) to 3.8 and 3.4% (on). The worker is the limit
in busy scenes, so that is about 2% more headroom there.

### Lighter IOP calls (iopcalls build, test)

`run-iopcalls-test.cmd` is the gifdirect build with this folder's `iop_imports.obj` and
`iop_emulator.obj` (`iopcalls/patch_iopcalls.py` and `patch_iostep.py` on fiopoll's IOP sources, built by
`iopcalls/build_iopcalls.cmd`). Two exact changes, each with its own switch:

* Cached library lookups (`PS2X_IOP_RESOLVE_CACHE`). When an IOP module calls a function that another
  module exports (the sound driver calling libsd, about 24,000 calls a second in battle),
  `IopImportRegistry::resolve` walked every registered export table and compared names one character at
  a time with `tolower`. The answer depends only on the name, the version and the registered tables, so
  the last four answers are kept per thread and dropped as soon as any table is registered, released or
  erased (a counter bumped by every change to the table list).
* The instruction that ends a fast batch runs at once (`PS2X_IOP_IOSTEP`). When the IOP fast loop
  stopped at an instruction it leaves to the interpreter (a sound register access, an import call, a
  syscall), `runCpu` ran its servicing pass (nothing can be due there: the batch limit stops short of
  every due DMA interrupt and guest callback), went round its loop, called the fast loop again, which
  stopped after 0 instructions, and only then called `step()`. Now the fast batch calls `step()` itself
  when it stopped that way inside its limit. Same `step()`, same state, same order; the empty servicing
  pass's one side effect (a counter read by two check modes) is repeated, and a `step()` that stops the
  CPU still ends `runCpu`'s loop.

Check modes (`=2` each): every cached answer compared with the walk; at every early `step()`, nothing
due and the fast loop stopping at that instruction again. 240 s bench with a battle: 4.2 million cached
lookups, 0 mismatches; 16.8 million early steps, 0 failed checks. `--resolve-walk` and `--iostep-old`
turn them off.

Two profiled pairs (`iopcalls/abprof.ps1`): `resolve` with what it calls goes from 0.7% of game-thread
samples to 0.2%, `step()` from 3.9 and 3.6% to 3.2 and 3.4%, and the IOP as a whole (`runEeCycles`)
from 28.6 and 26.4% to 26.2 and 25.9%.

Whole chain (schedlite to iopcalls): `inline/replay.ps1` replays every saved Fusion capture with the
iopcalls build and the schedlite build. All 23 give the same results, including the 434 per-frame RAM
hashes, with the game's 100 us file poll and with the 1 ms one (the replays do not load the file
module, so fiopoll itself is covered by the bench runs above).
A 900 s plain bench of the iopcalls build runs the whole pad script, reaches a battle and has no errors
and no audio underruns.

Against the darkbat build (`run-darkbat-test.cmd`, the last one played), two profiled runs each, 200 s
with a battle, at the bench's 60 fps cap: game-thread busy in the field 57.7 and 63.0% (darkbat) against
44.3 and 48.4% (iopcalls), in battle 87.5 and 82.1% against 71.0 and 78.7%; VU1 worker busy in the field
52.0 and 55.6% against 43.7 and 48.0%, in battle 62.6 and 60.7% against 55.8 and 52.4%.

### VU1 runs clear the timing arrays only when needed (vu1reset build, test)

`run-vu1reset-test.cmd` is the iopcalls build with this folder's `vu_core.obj` (`vu1reset/patch_vu1reset.py`
on kickbulk's `vu_core.cpp`, same compile line, built by `vu1reset/build_vu1reset.cmd`). Every VU1 run
(`VU1Interpreter::execute`, about 19,000 a second) started with `resetScheduler()`, which cleared the
interpreter's timing model: the flag, store and VF/VI/ACC write pipelines and the ready and latest-write
cycle of every register lane, about 4 KB. Those arrays are written only inside `run()`, by interpreted
instructions and by the hand-over from a translated program to the interpreter. A translated program
that runs to its end (every run in the bench) writes none of them, so after a full clear they stay clear.
The VU1 interpreter is now marked clear by a full clear; the mark is dropped at the start of every
`run()` and set again only when that run was a translated program that ran to its end. A marked
interpreter skips the array clear; the commit gate, the divider and EFU entries and the XGKICK state are
reset as before. VU0 always clears (it runs on another thread).

Check mode (`PS2X_VU1_LAZY_RESET=2`): every skipped clear compares the arrays byte for byte with the copy
taken at the last full clear, and every 64th fresh VU1 run goes through the interpreter instead of its
translated program, so clears after interpreted work are exercised too. Two 240 s bench runs with a
battle (without and with the forced interpreter runs): 3.7 million skipped clears each, 0 arrays found
changed. `--vu1-reset-old` (`PS2X_VU1_LAZY_RESET=0`) clears every run again.

Two profiled pairs (`vu1reset/abprof.ps1`): `resetScheduler` goes from 2.0 and 2.3% of VU1-worker samples
to 0.6 and 0.6%. All 23 Fusion replays give the same results as the schedlite build (434 per-frame RAM
hashes), and a 400 s plain bench runs the whole pad script, reaches a battle and has no errors and no
audio underruns.

### Texture uploads without a new buffer per piece (vifimg build, test)

`run-vifimg-test.cmd` is the vu1reset build with this folder's `ps2_vif1_interpreter.obj`
(`vifimg/patch_vifimg.py` on vifbulk's source, vifbulk's compile line, built by `vifimg/build_vifimg.cmd`).
When a texture upload (a GIF IMAGE transfer started by a VIF1 DIRECT) goes on in the next DIRECT,
`processVIF1Data` wraps the continuing qwords in a new IMAGE tag. It made a new `std::vector` of
16 + payload bytes, zero-filled it, wrote the tag, copied the payload, submitted it and freed it. The
packet is now built in one thread-local buffer that only grows: no allocation and no zero-fill. The tag
qword is written whole, its upper 8 bytes zero as the zero-fill left them. The GIF arbiter copies or
processes a packet before `submitGifPacket` returns, so the buffer is free again afterwards (a busy flag
falls back to the old vector if the call ever re-enters).

Check mode (`PS2X_VIF_IMAGE_BUF=2`): every packet is also built the old way and compared byte for byte.
240 s bench with a battle: 491,520 packets compared, 0 differ. `--vif-image-old` (`PS2X_VIF_IMAGE_BUF=0`)
builds a new vector each time again.

Two profiled pairs (`vifimg/abprof.ps1`): copies, zero-fill and heap calls from `processVIF1Data` go from
2.9 and 2.8% of VU1-worker samples to 2.1 and 2.0%.

Whole chain (iopcalls to vifimg): all 23 Fusion replays with the vifimg build give the same results as
the schedlite build (434 per-frame RAM hashes). A 1800 s plain bench runs the whole pad script, reaches a
battle and stays in it for the rest of the run, with no errors and no audio underruns. In that idle
battle the VU1 worker swings between about 55 and 100% busy for the whole run (as in the 900 s iopcalls
run): that scene is VU1-bound, not slowing down over time. A 150 s run of the menu pad script
(`bench\menu-pad.txt`: load, then Triangle) shows the menu at 54-57 fps. A 1800 s run of a fight script
(the bench pad script, then 30 rounds of 60 Cross presses and some walking) fights a battle for about
five minutes and goes on through the screens that follow, with frames every second, no errors and no
audio underruns.

### Play logging and F6 VU1 recording (playlog build, test)

`run-playlog-test.cmd` is the vifimg build (same speed) with `playlog/patch_playlog.py` applied to
vu1reset's `vu_core.cpp` (built by `playlog/build_playlog.cmd`). Before each launch the previous
`C:\shc\research\run.log` is copied to `game\playlogs\run-<date-time>.log`. Every 10 s the run log lists
the 8 VU1 programs that took the most time (`[vu1]   program #i entry=.. words=.. key=..: N ms, R runs,
U us/run`; `PS2X_VU1_PROG_STATS=1`). F6 in the game window records 96 VU1 runs of the scene on screen
into `game\vu1-captures\scene-<date-time>.bin` (VUC1 format, the replay tools' input); it can be pressed
again for another scene, and only the recorded runs go through the interpreter. `--no-capture` and
`--no-prog-stats` turn the two parts off. A 300 s bench with two timed recordings (test-only
`PS2X_VU1_SAMPLE_AT_SECONDS`) gave two 96-record files that replay in the offline tools, 0 interpreted
runs otherwise, no errors and no audio underruns.

### One more translated VU1 program (newprog build, test)

In one heavy area (user play 2026-12-10, 22:38-22:46) the game ran at 15-18 fps: the VU1 worker was busy
9.5-9.7 s of every 10 s with about 40,000 interpreted runs per 10 s (`untranslated entries: 01e8`). Before
and after that stretch there were none and the game ran at 55-60. The user's three F6 recordings of that
area hold a program that is not in the game's table (entry 0x01e8, 186 pairs, key 0xA6BDB144E14DD27C;
the other four programs in them are). `newprog/pick.py` keeps the 109 records that ran it,
`aot_gen` (claude-vu1v2) translates only it, and `newprog/merge.py` appends it to the darkbat program file
in `namespace newprog` (21 programs; its key matches none of the 20 old ones). The vu1reg passes
(`xform_flags.py`, `xform_plain.py`, `xform_lower.py`) and `newprog/combine.py` (vu1reg's, also accepting
`newprog::`) give `newprog_programs.cpp`, which `newprog/build_newprog.py` links over the playlog build
as `ps2EntryRunner.vulkan-newprog.exe` and writes `run-newprog-test.cmd`.

Replays (vu1reg's replay runner with this program file): the 109 records and all three recordings give
the same output, machine state and cycle counts as the interpreter (`PS2X_VU1_AOT=0`), also with
`PS2X_VU1_REG=0`. The new program runs about 8x faster than in the interpreter (109 records 0.38 ->
0.047 s); the three recordings replay 3.6-4.6x faster as a whole. A 300 s bench (the route does not reach
that area) boots with `21 built in`, 0 interpreted runs, no errors and no audio underruns, 56-60 fps.
Without the new program: `run-playlog-test.cmd`.

### Every VU1 program translated ahead of time (vu1all build, test)

The newprog program's microcode turned out to be stored uncompressed in the game's executable. `vu1all/mpgscan.py`
finds the VIF MPG uploads in `SLUS_210.41` (49 of them) and `vu1all/groups.py` joins them into 25 VU1 code
images; the other disc 1 files hold none in plain form, and disc 2's executable is the same file. `mkaot.py`
writes them as `aot_gen` input at the entries the game's programs use and `filter.py` drops the ones already
in the table. 34 are new: nine main drawing programs (entry 0x01e8) and 25 smaller ones; which of them the game
really starts is not known. `vu1all/make_input.cmd` runs these steps, the vu1reg passes and `addall.py`
(newprog's programs file plus the new ones in `namespace vu1all`); `vu1all/build_vu1all.cmd` links it over the
newprog build as `ps2EntryRunner.vulkan-vu1all.exe` (55 programs) and writes `run-vu1all-test.cmd`.
`--no-vu1-all` (`PS2X_VU1_ALL=0`) runs the 34 in the interpreter again. The launcher also sets
`PS2X_VU1_AOT_DUMP`, so a program that still has no translation is saved to `vu1-captures\untranslated.bin`.

Check (`vu1all/cmp.ps1`, `scan_main.cpp`): no recordings of these programs exist, so each runs on the state and
data of 780 recorded runs of other programs, as they are and changed at random (values, registers, flags, cycle
budgets), in the interpreter and translated; registers, flags, cycles, data memory and GIF output are compared.
About 139,000 cases, 0 differ. `cov.py` counts the translated blocks that ran: nearly all in most programs, the
least in #50 (27 of 67) and #54 (69 of 131). All nine recordings of real scenes replay the same as the interpreter.
On these made-up inputs the nine drawing programs run 2.5-6.4x faster than interpreted. A 900 s bench: 15.7M
translated runs, 0 interpreted, no errors, no audio underruns, mean 58 vblanks/s; but none of the 34 runs on
the bench route, so they have not been seen in the game yet.

### Lighter music: the third channel scan (scan3 build, test)

User play 2026-12-10, joined per 10 s from the run log and the CPU profile: from about 22:30 the sound CPU
(IOP) ran 10-15 million instructions a second instead of 3-5, its share of the game thread went from
12-16% to 35-42%, and in many 10 s stretches without VU1 trouble the game thread was 90-99% busy at
44-51 vblanks/s. A fresh load of the user's save from there shows the same, so nothing piles up: it is that
area's music. `iophist2` (instruction histogram): 41% of all IOP instructions are one loop of the sound driver,
`0x8cb08`, which tests 128 channels one at a time with one or two in use. It has the shape of the two loops
`iopscan` skips, and is now skipped the same way (`scan3/patch_scan3.py`): the loop's code is verified first and
registers, instruction count and IOP time end up as if it had run.

Check (`PS2X_IOP_SCAN_SKIP=2`, now with every register compared): 327,680 skips, 119,202 of them in the new
loop, 0 differ. `run-scan3-test.cmd` runs it; `--scan3-old` (`PS2X_IOP_SCAN3=0`) tests every channel again.
New log line `[iop-prof]`: where in IOP memory the sound work is (one random instruction per sample, 2,048
samples a line; `PS2X_IOP_PROF=0` = off). With the skip off it shows the loop at 22% + 21%.

### Sound driver translated ahead of time (iopaot build, test)

`iopaot/iop_gen.py` reads a dump of IOP memory (`iophist2`, `PS2X_IOP_PCHIST_RAM`) and writes the sound driver and
libsd as C++ (231 functions, 4,418 entry points; game code, so the output stays out of the repo).
`iop_aot.h` runs it in place of `runPlain`. Each piece first checks that its instructions are still in IOP memory
and that all of them fit in the budget; anything the fast interpreter does not run itself (sound registers,
library imports, overflow) leaves the piece before that instruction, in the interpreter's exact state. A
driver call is a C++ call. `iopaot/build_iopaot.cmd` links it over scan3 as
`ps2EntryRunner.vulkan-iopaot.exe` and writes `run-iopaot-test.cmd`; `--iop-interp` (`PS2X_IOP_AOT=0`) interprets
again, `PS2X_IOP_AOT=3` times both in turn.

Check (`PS2X_IOP_FAST2=2`: every batch translated, undone, run again in the old loop; registers, RAM,
instruction count and stop compared): 1,930 million instructions in two saves with different music, about two
minutes of battles among them, 0 differ, 98-99% of them in translated code. 33 instead of 87 clock ticks per instruction (2.6x). In a quiet room of that area
(12 voices): game thread busy 57.3% (vu1all) -> 53.8% (scan3) -> 47.9% (iopaot). A 900 s bench there: mean
59.8 vblanks/s, no errors, no audio underruns; that room has no battles.
Not yet played by the user.

### Run log written in the background (logasync build, test)

Every log line was written to `run.log` by the thread that logged it, and Windows sometimes takes long to
accept a write. In the user's 39 minutes of 2026-12-10 the main thread, which shows the picture and logs a
`[frame:upload]` line per picture, stood 47.6 s in log writes (up to 5.1 s in 10 s) and the game thread 12.8 s;
22 of the 110 slow 10 s stretches had more than 0.3 s of it. `logasync/log_async.cpp` sends stdout and stderr
through a pipe in memory (1 MB, minutes of log) and a thread copies it to the file, when the stream is a file.
The rest of the pipe is written on exit, abort and crash: tested three ways with file writes at normal speed and
30 and 300 ms slower (`PS2X_LOG_ASYNC_TEST=exit|crash|abort`, `PS2X_LOG_ASYNC_SLOW_MS`), no line lost. A kill
from outside can lose the last moment's lines.

`logasync/build_logasync.cmd` links it over iopaot as `ps2EntryRunner.vulkan-logasync.exe` and writes
`run-logasync-test.cmd`; `--log-sync` (`PS2X_LOG_ASYNC=0`) writes the log as before. Time in log writes over
90 s of a quiet room (`logasync/logwait.py`, from a CPU profile): main thread 2.7-3.2 -> 0.15-0.18 s, game thread
0.45-0.51 -> 0.01-0.04 s; the same with every file write 300 ms slower. The frame rate in that room does not change.
A 320 s battle bench and a 600 s bench of that room: no errors, no audio underruns. Battles, 185 s each: 58.1 and
58.4 vblanks/s with it, 55.1 without (random battles, so not a measured gain). Not yet played by the user.

### Faster drawing: uploads in order, palettes once (gsupload build, test)

In the user's slow stretches of 2026-12-11 the GS thread lost 3.1 of every 10 s waiting for the drawing helpers
before texture uploads: the game keeps its streamed textures in the top byte of pages the frame buffer uses, so
each upload overwrites a texture that queued draws still read (770-2,100 times in a 1-1.5 s capture). Two changes:

* `gsupload/patch_ring.py` (GS_FRONTEND): uploads, GPU sprites and VBlank snapshots that clash with queued draws
  go into the helpers' ring. The thread that brings the last of the 32 row strips to one does it; no strip goes
  past it before. The GS thread goes on decoding. Batch ends no longer wait while more commands are queued, and
  palette loads that load nothing (TEX0 of a texture without a palette) no longer wait at all. The GS thread in a
  quiet room with the frame rate unlocked: 79 -> 42% busy, and the limit moved to the helpers.
* `gsupload/patch_back.py` (GS_CPU_BACKEND): each helper drew each triangle once per row strip, and every time
  decoded the palette again, texel by texel, and tested every row for being its own. A palette is now decoded once
  per palette load and run of draws, a strip goes straight to its own rows, and strips without a row of the
  triangle stop before its setup. Bands are 8 rows instead of 4 (`PS2X_GS_BAND_SHIFT=3` in the launcher).

`gsupload/build_back.cmd` compiles both and links the offline bench, `gsupload/build_gsupload.cmd` links
`ps2EntryRunner.vulkan-gsupload.exe` over logasync and writes `run-gsupload-test.cmd`; `--gs-wait` = the GS thread
waits as before. Captures replayed offline: 0.87-1.30 s instead of 1.13-1.62 s (with 4-row bands). In the game, quiet room,
frame rate unlocked (a benchmark build, not for play): 68-75 -> 92-105 vblanks/s; with other programs busy on the
laptop 53-58 -> 74-79. Unlocked random battles: 62-69 vs 68-70, no measured gain (the game thread is the limit there).

Check (`gsupload/verify.sh`): 44 recorded scenes at 2, 3 and 8 helpers, GPU and CPU sprites: the final VRAM is the
same in all 176 replays; 102 more with random helper counts, band heights, spins and queue lengths: same, no hang.
900 s of the battle script and 540 s of the room at normal speed: no errors, no audio underruns. A 600 s room run
before that stalled once while Windows had the laptop in standby. Not yet played by the user.

### Disc 2 screen (disctray build, test)

At "Place Shadow Hearts II DISC 2 in the disc tray" Ctrl+F7 changed the disc but the game stayed on that screen.
Its disc code (`0x22aa10`) sits in state 3 until `sceCdStatus` returns 1, the tray is open; only then does it
check the disc type (state 2) and read the volume descriptor (state 1, `0x228880`: the volume set number is 0 on
disc 1 and 1 on disc 2). The port's `sceCdStatus` always said "pause". `disctray/patch_disctray.py` (CD.cpp) makes
it answer 1 once after a disc change the game was waiting for. `disctray/build_disctray.cmd` links it over
gsupload as `ps2EntryRunner.vulkan-disctray.exe` and writes `run-disctray-test.cmd`.

Checked from the user's end-of-disc-1 save: the gsupload build stays on the screen; this build goes on into disc 2
at once, and 11 minutes of random input there ran without an error. A save made on disc 2 loads after a restart:
the game starts on disc 1, asks for disc 2, and Ctrl+F7 goes on; with `PS2X_START_DISC=2` it does not ask.

### Menu numbers (printfix build, test)

Any text the game printed with more than one number had the second one 0: the menu's HP was `293/  0`, the cash
102,000 instead of 102,623 and the play time 15:00:35 instead of 15:35:00. Display only, saves were right. The game
saves each variable argument with `sd`, so each takes 8 bytes; the port's `vsprintf` stepped 4 and read the upper half
of the first number as the second. `printfix/patch_printfix.py` (LibC.cpp) steps 8; `PS2X_PRINTF_OLD=1` = as before.
`printfix/build_printfix.cmd` links it over disctray as `ps2EntryRunner.vulkan-printfix.exe` and writes
`run-printfix-test.cmd`.

### Memory card safety, Esc, VU0 math (safety build, test)

`safety/patch_safety.py` (MemoryCard.cpp, VU.cpp, LibC.cpp, ps2_runtime_fusion.cpp):
* At the game's first card call both card folders are copied to `card-backups\<date-time>` next to them if they
  changed since the last copy (`PS2X_CARD_BACKUP=0` = no copy). The start-up code touches the default card folder
  before the test card is set, so the copy waits until the folder is the one in use.
* A save cut off while it was written (its `icon.sys` still under the temporary name `xxxx.xxx`) gets `icon.sys`
  back. Renames are tried again for half a second, a failed write is reported to the game, files are flushed when
  closed, and closing the window waits (10 s at most) until 2 s after the last card write (`PS2X_CARD_SAFE=0` = off).
* Esc is Circle on the keyboard pad but also closed the window; it no longer does (`PS2X_ESC_QUIT=1` = it does).
* Checked against the game's own VU0 code: `sceVu0RotTransPers(N)` used its mode the wrong way round,
  `sceVu0InnerProduct` and `sceVu0Normalize` included w, `sceVu0CameraMatrix` missed the direction; `fabs` and
  `floor` on doubles read and wrote the wrong registers (a0/v0) (`PS2X_VU0_OLD=1`, `PS2X_FABS_OLD=1` = as before).

`safety/build_safety.cmd` links it over printfix as `ps2EntryRunner.vulkan-safety.exe` and writes
`run-safety-test.cmd`. Checked on a card copy with a cut-off save: the copy was made, `icon.sys` came back, the game
loaded the save, and Esc left the game running.

### VU1 drawing programs on three threads (vu1mt build, test)

Two VU1 drawing programs take most of the VU1 time in the field. What they send to the GS depends only on their
input in VU1 memory and on registers that two small setup programs load. `vu1mt/vu1mt_core.inc` (vu_core.cpp,
PS2_MEMORY.cpp, ps2_vif1_interpreter.cpp through `vu1mt/patch_vu1mt.py`) copies registers and VU1 memory into one
of 16 slots, queues "the packets of slot n" in the GS stream at that place and lets helper threads run the slots;
every other program first waits for all slots, so what a program sees never depends on timing.
`PS2X_VU1_PAR=0` = off, `2` = every run also done on one thread and compared; `PS2X_VU1_PAR_THREADS` 1-6 (3).

Check mode on the saves of the second half of disc 1, 4 minutes each with random input, up to 5.4 million runs
per save: 0 differing GS packets. Wales town, same input: 48.1 -> 53.5 vblanks/s on average.
`vu1mt/build_vu1mt.cmd` links it over safety as `ps2EntryRunner.vulkan-vu1mt.exe`, writes `run-vu1mt-test.cmd`;
`vu1mt/prof.py` sums a `PS2X_PROFILE` file by thread.

### Feedback draws in the helper ring (gsown build, test)

A draw that reads the picture it draws into stopped the GS thread until the helpers were done and was then drawn
there. `gsown/patch_own.py` (GS_FRONTEND, GS_CPU_BACKEND) puts it in the helper ring in order instead, with its own
texture page cache (`--own-wait` / `PS2X_GS_OWN_RING=0` = as before). Same VRAM on the 44 recorded scenes
(`gsown/verify.sh`); no speed change alone. `gsown/build_gsown.cmd` links it over vu1mt.

### Rare failures shown, pad released when minimized (robust build, test)

`robust/patch_robust.py`: a graphics device failure (`quick_exit(72)`) and an error on the game thread used to close
the window without a word; both now write a `[fatal]` line and show a message box (`PS2X_ERROR_BOX=0` = line only,
for unattended runs). While the window is minimized raylib reads no input, so a held button stayed down; the pad
now reads as released while minimized and for 0.25 s after. `vsprintf` cut every text at 255 characters; the
opening text window has a 512-byte buffer and now gets it, the two 64-byte callers are held to 64.
`PS2X_ROBUST_OLD=1` = all as before. `robust/build_robust.cmd` compiles, `robust/link_robust.cmd` links over gsown.

### Blur and glow sprites on several threads (ownz build, test)

In a real-time story scene with a sepia filter the game ran at 20-21 vblanks/s: two kinds of full-screen sprites
were drawn on one thread. `ownz/patch_ownz.py` (GS_FRONTEND, GS_CPU_BACKEND):
* A sprite that reads its own target is drawn by the serial-sprite threads when every texel a pixel reads comes at
  or after that pixel in the one-thread order (a second bilinear tap of weight 0 does not count). The one-thread draw
  then reads only values from before the draw, so the threads read their texels from a copy made before it.
  24-bit textures now too.
* A draw whose alpha test never passes, with a failing pixel keeping its depth, writes no depth, so a depth buffer
  over its texture no longer makes it a feedback draw.

`PS2X_GS_OWNZ_OLD=1` / `--ownz-old` = as before. Same VRAM on 46 recorded scenes, 184 runs (`ownz/verify.sh`); the
scene's recording replays in 0.5-0.8 s instead of 2.1-2.9 s. In the game, same input: 20-21 -> 59-60 vblanks/s in
that scene; Wales town unchanged. `ownz/build_bench.cmd` compiles, `ownz/link_ownz.cmd` links over robust.

### Two more VU1 programs on the helper threads, runs finished in order (vu16 build, test)

The area sweep (`soak/sweep.py`, 361 disc 1 areas) found forest and street areas at 23-36 vblanks/s. `soak/busy.py`
on a `PS2X_PROFILE` file: the MTVU worker 93-98% busy, its helpers 8%; two VU1 programs that vu1mt runs on one thread
(keys 69ca7f8fcc218a84, 812 words, and e12ac94d257af736) took most of the time. `vu16/patch_vu16.py` (vu_core.cpp of
vu1mt) lets them run on the helper threads as well; `PS2X_VU1_PAR_KEYS` = the keys to add (hex, comma-separated),
`none` / `--vu16-old` = only the vu1mt pair. Same random input, same areas: 30-43 -> 54-60 vblanks/s in the slow
stretches.

Check mode then found a vu1mt bug in HE_07_U: one object is drawn by a chain of D873.. runs that each go on from the
one before (count in VU1 qword 020, saved loop state in 024, vertices in 021-022, registers and buffers with them);
queued in parallel, the later ones started from the state before the chain, 202 runs drew other packets. Runs now
count as finished only in queue order, and a run whose qwords 020 and 024 at the start are not what the run before it
left there is run again on what one thread would have had: that run's registers (vf2-vf14 from a setup program in
between), its memory and the VIF writes since. A study over about 900,000 such reruns on any fixed store qword in four
areas: only those with both 020 and 024 different changed packets. `PS2X_VU1_PAR_ORDER=0` = as before, `2` = run again
on any fixed qword. The fixed store qwords are read from each program's code (`vu16/vuscan2.py` lists them offline).
Check mode in HE_07_U and the slow areas: 0 differing packets; about 1,200 reruns per 10 s in HE_07_U, none in the slow
areas. `vu16/build_vu16.cmd` links it over ownz.

### Music speed fix (musicfix build, test)

The battle music played about twice as fast as on the PS2, same pitch. The sound driver (SDRV_IOP.IRX) uses two
IOP timers: a 1 ms timer (16-bit, compare 0x9000 from `USec2SysClock(1000)`), and a 32-bit timer that waits for the
next note. Both handlers read the counter and return the next compare: the period, or counter + 1536 when they ran
late. Before arming the note timer, the driver subtracts the counter (the time already spent) from the wait. The
port restarted the counter only after the handler had run, so the handler saw a whole period on it: every other
note wait shrank to 1536 cycles, and the 1 ms timer stretched and wrapped (about 780 ticks per second instead of
1000). `musicfix/patch_musicfix.py` (IOP timer manager of ioptrim) puts the counter back to 0 at the compare match,
before the handler, as the hardware's zero-return mode does; the next match counts from there.
`PS2X_IOP_TIMER_ZR=0` / `--music-old` = as before. Same save and input: the 1 ms timer exactly 10,000 per 10 s
(was 7,400-8,500), note-timer interrupts 6,700 -> 4,456 and key-ons 3,844 -> 2,703 over the same 3 minutes.
`musicfix/build_musicfix.cmd` links it over printfix (`ps2EntryRunner.vulkan-musicfix.exe`) and over vu16
(`ps2EntryRunner.vulkan-vu16m.exe`, `run-vu16m-test.cmd`).
The 20 saves 4 minutes each with random input, on both: 0 errors, 0 audio underruns, the 1 ms timer at 10,000 per
10 s on every save; 59.5 (printfix base) and 59.3 (vu16 base) vblanks/s on average.
Stuck notes (found in play): a handler the port runs late can return a compare the counter has already passed;
on the PS2 the handler runs at once and never does. With the counter restarting at the match, such a compare
waited for a full wrap, about 2 minutes for the 32-bit note timer, and the note playing then held. Such a compare
now matches at once (`[iop-timer] late compare` in the log). Same saves and input: note-timer stalls of 80-140 s
on 5 of 20 saves -> none. `run-vu16m-test.cmd` now has the sound 180 ms behind the picture, as printfix.

### Palettes taken from their upload (clutring build, test)

In IN_00_U (disc 2, about 44-48 vblanks/s in its heavy stretch) the GS thread lost 3.6 of every 10 s on fences
before palette (CLUT) loads, about 3,400 per 10 s: the game uploads a 16x16 or 8x2 palette and loads it right
away, and the load waited for all queued drawing so that the backend could read the palette from memory.

* `clutring/patch_clutring.py` (GS_FRONTEND of ownz), step 1: a CLUT load that reads nothing (CLD 4/5 with the
  CBP kept, or a palette format the backend does not load) runs at once; the GS thread keeps a copy of the
  backend's two CBP registers to know. In this game nearly all loads are CLD 1, so no measured gain alone.
* `clutring/patch_ring.py`, step 2: when queued ring uploads hold the palette, the GS thread takes each entry from
  the newest upload of it at CBP (CT32/CT16, from 0,0, first piece of its transfer, not done yet) and sets the
  palette in the backend (`SetClutUnlocked`, in a copy of `gs_cpu_backend.h` that the patch script makes in
  `inc/`). Small uploads to other blocks of the same page (another palette) are passed over. A palette with
  entries no queued upload holds waits as before (reading those from memory gave other palettes in check mode),
  as does anything else.
  The game often uploads a 256-colour palette and later only its first 16 colours (8x2), for T8 textures; in
  battles and boss skills the waits for those cost up to 2.8 s of every 10 s on the GS thread.

`PS2X_GS_CLUT_FORWARD=0` = step 1 only, `PS2X_GS_CLUT_SKIP=0` = no step 1, `--clut-wait` = both off, as before;
`PS2X_GS_CLUT_CHECK=1` = check mode (each palette taken from an upload is also loaded the old way and compared).
`clutring/build_clutring.cmd` links `ps2EntryRunner.vulkan-clutring.exe` over vu16m and writes
`run-clutring-test.cmd`. IN_00_U, same save and input, twice each: 47.8-48.1 -> 50.2-50.9 vblanks/s in the heavy
stretch, palette fences 3,400 -> 0 per 10 s (about 310,000 palettes per run taken from uploads). Quiet saves: same.

Check (`clutring/verify.sh`): the 44 recorded scenes at 2, 3 and 8 helpers, GPU and CPU sprites, final VRAM the
same in all 176 replays. Check mode (waits after each palette it checks, so fewer are taken): IN_00_U, five disc 1
saves and a disc 2 battle, about 20,000 palettes compared, 0 differ. A battle start on disc 2: palette waits 128
(2.8 s) -> 0 in its heaviest 10 s. The 20 disc 1 saves and four disc 2 saves 4 minutes each with random input (with
the memory reads still on): 0 errors, 1 audio underrun while Windows put the laptop in standby. The user's 71-minute
disc 2 session on the first version (palettes from one whole upload only): no error, 58.2 vblanks/s on average;
in a boss skill the drawing helpers were the limit (4.3 of 10 s waiting for ring space) besides palette waits.

### Album photo and screen copies (albumfix build, test)

After Anastasia's Album the battle could show garbled ring backgrounds, noise on the menu and save screen, or a
black screen; the second use often brought it back when the first was clean. Not a regression: printfix does it too.

* The album takes its photo with a second copy of the SDK's `sceGsExecStoreImage` in the game code (0x35A7D0,
  called from 0x359280). It reads the screen back through VIF1: a VIF1 DMA with the request (MSKPATH3, FLUSHA,
  DIRECT with BITBLTBUF/TRXPOS/TRXREG/FINISH/TRXDIR=1), then VIF1_STAT.FDR and a VIF1 DMA to memory
  (`D1_CHCR=0x100`). The port has no VIF1 read direction: it ran the photo buffer's old contents as VIF1
  commands (stray unpacks, invalid VU1 instructions, GIF packets, MSKPATH3 left set), and the photo was whatever
  the buffer held. `albumfix/albumfix.cpp` replaces 0x35A7D0: the request from the game's struct goes to the GS
  and the result into the buffer (the struct's +0x80 is a buffer object, its data pointer at +4).
* The ring and menu copies use the runtime stub `sceGsExecStoreImage` (0x2011E8). It sent the request as a GIF
  DMA at once, while the half-size scene drawn just before could still be on the VU1 worker (old contents), and
  the port drops a GIF DMA while D_CTRL.DMAE is off and parks it while PATH3 is masked (nothing back). It now
  waits for the VU1 worker and queued drawing and sends the request to the GS directly.

`PS2X_STORE_READBACK=0` = the game's own VIF1 readback as before, `PS2X_STORE_DIRECT=0` = the stub as before.
`albumfix/build_albumfix.cmd` links `ps2EntryRunner.vulkan-albumfix.exe` over clutring and writes
`run-albumfix-test.cmd`. Checks: a scripted fight on a disc 2 save (boss, Album > Aqua Raise, the ring pressed at
fixed times) on the logging build: three album uses in one battle, each photo 688,128 bytes read, every ring
background after them clean, no invalid VU1 instruction, 0 errors; the user's fights by hand on that build: clean.
Menu copy on a disc 1 save on this build: 0 errors.

### Glass shatter at battle start (tri16 build, test)

The screen that breaks into shards when a battle starts is drawn as about 2,000 triangles per picture, textured with a
16-bit copy of the screen. Those went through the one-pixel-at-a-time triangle loop, and three full-screen 16-bit
clears and one 16-bit upload per picture went pixel by pixel too. `tri16/patch_tri16.py` and `tri16/patch_fill16.py`
(over ownz's GS_CPU_BACKEND.cpp) add 16-bit textures to the 8-wide triangle loop and 16-wide rows for 16-bit fills and
uploads. `PS2X_GS_TRI16=0` = as before. `tri16/build.cmd`, then `tri16/build_game.cmd`.

### Moving picture in the Graveyard scene (scenevid build, test)

In GY_05_U (disc 2) the panel with Jeanne's memory showed garbage. It is a 256x256 "ipum" video, 120 intra-only
pictures in the PS2 IPU's own format, which the game's player (0x245ED0) decodes with the IPU registers; the port has
no IPU, so the two picture buffers kept old memory. `scenevid/scenevid.cpp` replaces the player and decodes with
FFmpeg's `ipu` decoder (0.8 ms per picture). `PS2X_SCENE_VIDEO=0` = as before. Confirmed by the user in the scene.

### Lightning moves of the late bosses (ring and animname builds, test)

A lightning move with many hits dropped to 14-30 pictures/s, with the game thread and the drawing both at their limit.

* Drawing: the glow is dozens of layers of a 64x64 4-bit texture over most of the screen. `ring/patch_ring.py` (over
  tri16's GS_CPU_BACKEND.cpp) unpacks the texture once per triangle. Heaviest capture 0.286 -> 0.220 s; 8 of 8
  captures and 720 of 720 random lists give the same picture. `PS2X_GS_RING=0` = as before.
* Game thread: effects set every animated value by its name, comparing strings. `animname/animname.cpp` does the common
  names (rotateZ, scaleX/Y, transX/Y/Z, PolColR/G/B/A on parts of kind 6) directly; everything else runs the game's
  code. `PS2X_ANIM_NATIVE=0` = as before, `2` = both, compared: 11 million calls at the boss and on four other saves, 0
  differ.

Both switched on and off every second inside one fight (three fights; separate runs differ too much, the boss picks
other moves): +22% pictures/s in the slow stretches, faster in 43 of 49. The worst moment is still 14 -> 18.

### Music stop that never answers (musicfade build, test)

After the final boss the picture stayed white. The game's sound manager stops a piece of music by asking the sound
driver and waiting for its reply (manager +0x4e5 = 3, +0x4e6 = 1 until the reply's callback 0x38CF40 raises it to 2);
the reply never came, and the end of the battle waits for the sound manager. Raising that one byte in the running game
let it go on to the ending. `musicfade/musicfade.cpp` wraps the manager's update (0x386680) and does the same when the
reply is 90 frames late, counted after the fade time the game asked for. Replies normally take about 25 frames.
`PS2X_MUSIC_STOP_TIMEOUT=0` = off, `N` = frames; `PS2X_MUSIC_STOP_LOG=1` = a line per stop and reply (on in
`run-gamefast-test.cmd`). Why the reply went missing is not known. Test: the reply dropped on purpose at the end of a
lost fight against the final boss: with the fix off the screen stays black, with it the game goes on after 150 frames.

### Less work per guest call and malloc (gamefast build, test)

In a 60-minute session to the end of the game, the stretches below 45 vblanks/s had the game thread 90-99% busy, and
much of it was the port's own overhead. `gamefast/build_gamefast.cmd` (over musicfade) changes four places, all with
the same results as before:

* Guest malloc and free keep a list of the free blocks only (`heap_index.h`) instead of walking up to thousands of
  allocated ones. `PS2X_GUEST_HEAP_INDEX=0` = as before, `2` = both, compared. 1.2 million random calls offline
  (`fuzz.cmd`): same addresses and same free list.
* `dispatchGuestBranch()` has a short path for an ordinary call; calls tied to a probe, a replay or one of the game
  fixes take the old function. `PS2X_FAST_DISPATCH=0` = always the old one. The EE timer step's usual case is now a
  few instructions without a stack frame.
* `isSpecialAddress()`, run before most guest memory accesses, returns at once below 0x10000000.
* The IOP step leaves early when no sample is due and every IOP thread waits past the new time.
  `PS2X_IOP_QUIET=0` = always the long path.

The same boss fight, traced for 75 s: game thread 2.10 -> 1.87 billion cycles per second, 3.12 -> 2.53 in the slow
stretches. The fight's slowest moment stays at 32-36 vblanks/s, as drawing is the limit there now.
Random play on eight saves of both discs, 200 s each, with every allocator call compared (about 600,000 calls): 0
differ, 0 errors, 0 audio underruns, 58.8-60.0 vblanks/s on average per save.

### Transparent parts of glow layers (ringskip build, test)

With gamefast the lightning moves are limited by drawing, and over half of what the glow layers draw is transparent.
`ringskip/patch_ringskip.py` and then `ringskip/patch_ringrows.py` go over ring's GS_CPU_BACKEND.cpp:

* Groups of 8 pixels whose texels all have source alpha 0 are left out, as the blend gives back the frame there. Small
  triangles also do no Z work when their alpha test never lets Z through. `PS2X_GS_RING_SKIP=0` = as before.
* The unpacked texture is now used for small glow triangles too: only the texture rows a screen line can read are
  unpacked, when they are first needed. `PS2X_GS_RING_SMALL=0` = whole textures and big triangles only, `N` = pixels
  per drawing thread from which a triangle takes this path (64).

13 of 13 captures and 1,120 of 1,120 random list runs (`ringskip/fuzzskip.py`; `SMALL=1` small triangles, `HARD=1`
extreme perspective) give the same picture. Replayed with 8 drawing threads, against ring: 6-15% fewer processor cycles
in the four boss captures, 18% in a lava scene. Both switched on and off every second inside one boss fight, three
fights: +11% pictures/s in the slow stretches, faster in 34 of 45 comparisons. The heaviest moments still drop to about
27 vblanks/s. Also tried there: 5 drawing helpers instead of 8, no gain (8 was 2% faster, within the noise).
Random play on seven saves of both discs, 200 s each: 0 errors, 0 audio underruns, 58.5-60.0 vblanks/s on average per
save.

### Hot game functions translated again (hotgen build, test)

The recompiled code keeps every PS2 register in memory and writes the program counter at every instruction, so the
compiler can do little with it. `hotgen/hotgen.py` rewrites the hottest functions of a boss fight with the registers in
local variables: same operations in the same order, written back before anything else can see them. 185 of 200 functions
are converted; 14 giant ones are left out (half of the code, 5% of the time) and one is already native code. The list
and the output come from the game and are not in the repository. `hot_swap.cpp` puts them in the function tables at
start-up, only where the entry still points to the original. `PS2X_HOTGEN=0` = as before.

Old against new offline (`hotgen/hottest.cpp`, random registers over memory dumps): about 462,000 runs, 9.6 million
memory accesses and calls compared, 0 differ, 81% of the code blocks reached. Also from real inputs: a test build
(`hotgen/rec`) records the registers at calls of these functions with a copy of the RAM, 84 moments in five saves and
a boss fight; replayed as recorded and with a few registers changed (`rec/replay.sh`): 3.1 million runs, 0 differ. The
blocks never reached (19%) are untested.
Switched on and off every second inside one boss fight: the game thread needs 40% fewer cycles per picture in the slow
stretches and 23% fewer elsewhere (fewer in 39 of 39 comparisons, one fight). Pictures/s there hardly change (+2.5%,
near the noise): the drawing thread is the limit now.

### Full-screen copies on all drawing threads (ownsplit build, test)

A draw whose texture pages overlap the pages it writes ran on one thread with the helpers stopped. Full-screen 512x448
copies were counted as such because their texture is declared 512x512; they took 2-8 ms each. `ownsplit/patch_own.py`
(over clutring's GS_FRONTEND.cpp) uses the texels a sprite really takes, and also splits draws whose pixels each read
only themselves. `PS2X_GS_OWN_SPLIT=0` = as before.

80 of 80 capture checks and 320 of 320 random sprite lists (`ownsplit/fuzzown.py`) give the same picture. Replayed with
8 drawing threads, against ringskip: 9-23% less time in seven of nine captures, two unchanged. Switched on and off every
second inside one boss fight, three fights: +3% pictures/s in the slow stretches, faster in 15 of 26 comparisons, so
barely above the noise.
Also tried, no gain and not kept: helpers pinned to cores, weaker waits between uploads and draws, and leaving out
repeated palette loads and page checks.

### Shown picture read by rows (presfast build, test)

The window thread turned video memory into the shown picture pixel by pixel through a function table, after a second
4 MB copy of it. `presfast/patch_pres.py` (over ringskip's GS_CPU_BACKEND.cpp and ownsplit's GS_FRONTEND.cpp) reads
whole rows for 32- and 24-bit pictures and works on the snapshot the window already holds.
`PS2X_GS_PRESENT_FAST=0` = as before.

Offline: 4.45 -> 0.96 ms per 640x448 picture. 9,000 random display set-ups (`presfast/prestest.cpp`) and 80 of 80
capture checks: same pictures. In random play the window thread needs about half the cycles (1.35 -> 0.68 and 1.15 ->
0.62 billion per second on two saves). It gives no measurable pictures/s, as the window thread was not the limit.
Also tried on the drawing threads, no gain and not kept: waiting with MONITORX/MWAITX instead of spinning.
hotgen, ownsplit and presfast together: random play on twelve saves of both discs, 200 s each, 15 minutes on one of
them and a boss fight: 0 errors, 0 audio underruns, 59.0-60.0 vblanks/s on average per save.

### Freeze at a change of music (irqgate build, test)

Rarely, about a second after an area appeared, the picture stopped for good while the music went on, with no error in the
log (twice in 675 logs of random play, then caught live after 288 area jumps). The game (0x3B8270) was waiting without a time
limit for a sound upload. The data had arrived on the IOP, but the sound driver thought the upload before it was still
running: that flag shares a byte (0x902C8) with others, and the driver changes one of those with interrupts off when it
starts a piece of music. The port only noted "interrupts off", so the upload-finished interrupt could come between the read
and the write of that byte; the old value was written back and the next upload never started.

`irqgate/patch_irqgate.py` (over gamefast's IOP sources) lets what is due wait while a thread has interrupts off or a
handler runs, as on a PS2, for at most about 5 ms. `PS2X_IOP_IRQ_GATE=0` = as before.

`irqgate/build.py aim` builds a test program that puts the interrupt into those few instructions. As before: the first hit
froze the game in the same loop as the live case. With the fix: 319 hits in 100 area jumps, no freeze. Music stops change the
same byte; the one hit there without that part of the fix did no harm, so covering it is a precaution. Random play on twelve
saves of both discs, 200 s each, with the same input as for presfast: 0 errors, 0 audio underruns, 59.6-60.0 vblanks/s on
average per save (presfast: 59.0-60.0).
Tools: `soak/hop.py` jumps between areas in random order and leaves a frozen game open; `soak/threads.py`, `soak/ramread.py`
and `soak/iopram.py` read its threads, main memory and IOP memory from outside (`hop.py` expects `ramread.py` in `he0/`).

### Main threads first (prio build, test)

In the heaviest areas (GI_01_N, FU_17_U, SM_30_U) the game keeps about 13 of 16 processor threads busy, and other programs
want some too. Windows gave them all equal turns, so the whole picture waited whenever one of the few threads everything else
depends on had to queue for a core. `prio/patch_prio.py` (over gamefast's memory sources) raises those six: the game thread, the
VU1 worker, the GIF thread and the three VU1 helpers. `PS2X_THREAD_PRIORITY=0` = as before, `1` = only a little. It stays off on
processors with fewer than 8 threads, where it was not tested.

Measured with `soak/priab.py`, which switches the priorities of one running game from outside every few seconds, pictures/s:

| | All stretches | Slow stretches | Better in |
|---|---|---|---|
| Quiet PC | 54.3 -> 57.2 | 49.7 -> 55.0 | 6 of 6 slow ones |
| Four busy programs beside it | 53.6 -> 55.7 | 44.0 -> 52.2 | 5 of 6 |
| Game held to 8 processor threads | 43.0 -> 46.8 | 40.6 -> 44.9 | 15 of 20 |
| Ordinary play, save 20 | 59.0 -> 59.0 | none | - |

Raising the GS worker or the whole process as well added nothing clear. Random play on twelve saves of both discs, 200 s each:
0 errors, 0 audio underruns, 57.8-60.0 vblanks/s on average per save. That is a little less than the irqgate soak (59.6-60.0) on a
quieter PC; two of the saves played again with the change off and on in turn, four runs each: 57.6 and 57.7 pictures/s. The dips
left come with bursts of other programs (editor, virus scanner, Windows memory compression).
Tools: `soak/sysload.py` logs the processor use of every program and the game's memory; `soak/bgload.py` is the artificial load.

### Memory used again instead of asked for again (cmdpool build, test)

The game took about 19,000 page faults per second, all the time. `soak/faultwatch.py` names the code behind them: the shown
picture got a new 640x512x4 buffer every frame, 320 pages that Windows had to clear and map. `cmdpool/patch_pool.py` (over
presfast's GS sources) changes three things:

* The buffer of a picture no longer shown is used for the next one. `PS2X_GS_FRAME_REUSE=0` = as before.
* The blocks of the drawing queue (496 bytes per command, allocated on one thread and freed on another) go round in a pool.
  `PS2X_GS_CMD_POOL=0` = as before.
* The history for the debug panel and a fault log, the whole drawing state for every draw and register write, is off.
  `PS2X_GS_DEBUG_HISTORY=1` turns it on again.

Switched on and off inside one running game (`cmdpool/build.py ab`, `soak/priab.py`) in the heaviest areas: the GIF thread needs
30.4 instead of 36.6 million cycles per picture, page faults go from about 18,000 to nearly 0 per second, pictures/s stay the same
(55.5 both ways), as the GIF thread is not the limit there. Ordinary play: -0.6 +-0.5 pictures/s on save 24, +0.6 +-0.5 on save 16.
80 capture checks: same picture. Random play on twelve saves of both discs, 200 s each: 0 errors, 0 audio underruns, 55.3-60.0
vblanks/s on average per save. The lowest, save 24, ran at 59.4-59.9 when played again with the change on and off.

### Less bookkeeping on the GS thread (lean build, test)

In the heaviest areas the GS thread, which hands the draws to the drawing helpers, is busy all the time, and much of that is
bookkeeping. `lean/patch_lean.py` (over cmdpool's GS frontend):

* The game loads each palette about 13 times per upload. A palette taken from a queued upload is kept in a small table and used again
  while no ring work was posted since, the upload is still listed and no queued draw writes its pages; when it is the palette in use
  already, nothing is copied at all.
* The next drawing commands are fetched into the cache ahead of time, and the state of a draw is compared with the one before once per
  command, not up to four times.
* Always: page masks compared 128 bits at a time, the strips of a draw without a loop, no heap block per ring barrier.

`PS2X_GS_LEAN=0` = the first two as before. Switched on and off inside one running game (`lean/build.py ab`, `soak/priab.py`) in the
heaviest areas: the GS thread needs 34.5 instead of 39.2 million cycles per picture, pictures/s 54.6 against 53.6 (+1.0 +-0.9, not
certain; the PC was busy). Ordinary play on two saves: +0.2 +-0.2 and -0.1 +-0.8. 80 capture checks and 1,440 random palette lists
(`lean/fuzzclut.py`): same picture. Lists without the texture flush a game sends after an upload give either of two pictures
depending on timing, with or without this change. Random play on twelve saves of both discs, 200 s each: 0 errors, 57.6-60.0 vblanks/s
on average per save, one audio underrun in a burst of other programs (13-15 of 16 processor threads busy).

Also tried: 64 instead of 16 VU1 runs ahead of the GIF thread and 16384 instead of 4096 queued GS commands. Slower (53.4 -> 49.8
pictures/s in the slow stretches), so left out.

### Searching a model that is not loaded (nomodel build, test)

An automatic tour of the disc 2 areas on the lean build stopped for good in SO_00_U, 138 areas without an error before it. Read from the
frozen game: an event script (command 0x6AA, 0x34C320) looked for the part `ROOT` of the player's character while that character had no
model. 0x2406B0 searches a model by calling itself for the first child and next sibling of a part. An empty model is address 0, low
memory reads as zeros here, so part 0 has part 0 as its child: the search never ends and its stack runs down through all of the game's
memory. The tour had just forced a jump out of the area, so the jump probably landed in the middle of the script; not seen in ordinary
play, and 30 more forced jumps into the area were clean.

`nomodel/nomodel.cpp` (lean plus one function): a search in an empty model (an address below 0x100000) gives 0, the game's own "not
found", and a line in the log. `PS2X_MODEL_GUARD=0` = as before; `PS2X_MODEL_GUARD_TEST=<n>` gives every n-th search an empty model.
With every 50th search emptied, the picture stopped at the first one with the guard off (twice, the same endless search in the trace);
with it on more than 250 of them went by and the game went on. The tour of all 167 disc 2 areas (138 on lean, the last 29 on
nomodel): 0 errors, one audio underrun, 59.4 vblanks/s on average, the same as the irqgate tour; no search in an empty model came up
by itself on nomodel.

Tools: `soak/stacks.py` prints the call stacks of the threads of a running or stuck game from outside, `soak/regs.py` its register
contexts by address range. `soak/sweep.py` stops when two areas in a row cannot be tried (a disc 1 save with disc 2 in the drive, for one).

### Animating a model that is not loaded (nomodel2 build, test)

58 functions of the main program call themselves. The short ones that walk through lists or models were read for the same fault; the
longer ones were not. One more can be handed an empty model: 0x240840 puts an animation on every part of a model, and four of its callers do not test for a model. `nomodel2/nomodel.cpp` (nomodel
plus this function) leaves the animation out for an empty model and says so in the log; `PS2X_MODEL_GUARD=0` turns both guards off,
`PS2X_MODEL_GUARD_TEST2=<n>` gives every n-th call an empty model. With every 20th emptied: guard off, the picture stopped for good at the
first one; guard on, two went by and the game went on at 60. Not seen in the game by itself.

Random play on the twelve saves (nomodel, 200 s each): 0 errors, 0 audio underruns, 56.1-60.0 vblanks/s on average per save, the slower
ones while other programs were busy. Tour of all 361 disc 1 areas, 236 on nomodel and 125 on nomodel2: one error (the scene below), one
audio underrun, 59.4 vblanks/s on average. No empty model came up by itself in either run. The slower areas follow the
load of other programs, not the build: four of them on irqgate and nomodel2 in turn gave 47.3 and 48.4 with about 8 processor threads
taken by other programs, 59.5 and 55.4 with 4 to 5. On a quiet PC both run the heaviest (MS_09_U) at 60.

Two areas stop on the tour for reasons of the tour itself. OP_01_U (the opening) never shows a picture when jumped into, on every build
since the first tour. SH_00_U plays a scene that puts Lucia alone in a team, "The Dancer"; with a save from before Lucia joins, the menu's
list of characters does not hold her, the game's search for her has no end check, runs past the list and calls address 0. In ordinary
play she is in the party by then.

### Less memory (tlsfit and bufage builds, test)

Save 10 with random play needs 519 MB after three minutes on nomodel2 and 382 MB on bufage. `soak/memwatch2.py` lists the private memory
blocks of a running game once a minute, `soak/sizes.py` sums them by size and `soak/memdiff.py` compares two lists.

* About 60 blocks of 2.9 MB, nearly empty: Windows copies all per-thread variables of the program for every thread that starts, those of the
  graphics driver too. 2.88 of the 2.90 MB were one 48 KB table of the sprite drawing, which existed once for each of the 60 variants of that
  function. `tlsfit/patch_tls.py` (over cmdpool's GS backend) has one table per drawing thread, made when it first draws such a sprite: 93 KB per
  thread instead of 2,974. 80 capture checks: same picture. The drawing needs 2-4% fewer processor cycles on four captures
  (`tlsfit/cycles.py`). No switch for this one.
* The buffers kept for transfers to the VU1 worker and the GIF thread only ever grew, up to 96 MB, and were never given back.
  `bufage/patch_age.py` (over prio's `PS2_MEMORY.cpp`) frees the ones nobody used for 30 s. `PS2X_DMA_POOL_AGE=<seconds>`, 0 = never, as before.

Does it still grow? One game, 66 minutes without a restart, sent through 16 areas nine times without any other input (pgo3 build, `soak/sweep.py`
with SWEEP_REPEAT and `soak/memfollow.py`, which lists the memory of the running game every 30 s): 399 MB on average in the first round, 410 to 415 in
the eight after it, never above 421. 0 errors, 0 audio underruns, 58.8 vblanks/s on average with other programs running beside it. On
nomodel2 save 10 went from 560 to 647 MB in 40 minutes of random play.

### A fresh compiler profile (pgo3 build, test)

The compiler decides from a recording of an earlier run which code is worth making fast (profile-guided optimisation). The game still used
the one of 2026-11-29, which by now fitted 64% of the recorded code. `pgo3/` makes a new one for the bufage build:

* `build_pgo3.py train` links a version that counts how often each path runs. It is 2 to 10 times slower, so `drive.py` presses the buttons by
  the game's own clock and `train.sh` takes the counts once a minute (four saves, 14 minutes each).
* Walking about hardly touches the drawing code that battles use. `replay_hook.cpp`, only in that version, draws saved captures instead of starting the
  game (`replay.sh`, one at a time: running copies share their counters).
* `merge.sh w6 6` puts both together, the captures counted six times; `build_pgo3.py use` links the game with the result. The recording itself is
  not in the repository.

With counts from walking only, drawing got 3-5% faster in half of the test scenes and not at all in the others. With both: 2.5-8.6% fewer processor cycles on
six captures, one of them also in the recording (`tlsfit/multi.py`: programs in turn, one drawing thread). Other programs that share the cores make
such numbers look bigger: the same comparison on a busy PC gave 7-17%. In the game (`soak/bldab.py`, bufage and pgo3 in turn, three runs each,
standing in MS_09_U, HE_07_U and SM_30_U): 414 instead of 436 million cycles per picture for all threads together, no thread slower; all three run at 60 with
both. 80 capture checks: same picture.

Against nomodel2 the memory fixes and the profile add up to about 10% fewer cycles per picture (AD_12_U, AR_07_U, HE_06_U, HE_09_N and SK_06_U on a
quiet PC; two runs of pgo3, one of nomodel2), both at 60 vblanks/s.

Random play on the twelve saves, 200 s each: 0 errors, 0 audio underruns, 58.7-60.0 vblanks/s on average per save. Tour of 90 disc 1
areas (every fourth): 0 errors, 8 audio underruns, 59.0 vblanks/s on average; nomodel2 on the same areas right after: 6 underruns, 59.7. Other
programs were busier during the first of the two; five of the nine areas that dropped on either build could be tried again and ran at 60 with pgo3 on a quiet PC (`soak/toursum.py` sums up a tour).

Tour of all 167 disc 2 areas: 0 errors, 0 audio underruns, 59.6 vblanks/s on average, lowest 48; 11 jumps ended in another area. Tour of 93 more disc 1
areas: 0 errors, 0 audio underruns, 59.3 on average, 3 jumps ended in another area. Five of the 93 dropped below 55 (GT_10_U to 27) while other programs
used 5-10 cores; four of them could be tried again with nomodel2 and pgo3 in turn, two runs each, and pgo3 ran at 60 in all eight. A last tour of
36 disc 1 areas: 0 errors, 0 audio underruns, 59.4 on average, one jump ended in another area. The last 143 disc
1 areas on 2026-12-28, in two parts: 0 errors, 7 audio underruns, 59.7 and 58.9 on average, 5 jumps ended in another area. pgo3 has now been sent to all areas of
both discs. Seven areas of that evening dropped, to 22 at the lowest, with other programs on up to 12 cores. Five of them could be tried again in turn with
nomodel2, two runs each: four ran at 60 in both runs of pgo3, PA_06_U at 58.7 and 60. The other two, RU_05_N and SA_01_N, ran at 60 in a short tour later.
Random play with other input on the twelve saves, 240 s each: 0 errors, one audio underrun, 57.7-60.0 on average per save, at most 450 MB. The two slowest
saves (14 and 24: 58.0 and 57.7) gave 59.9 and 59.5 when repeated with the same input.

The first part had stopped early: random input saved the game on the disc change screen, so every restart asked for disc 2. `soak/sweep.py` now takes a
fresh copy of the save at every start. `soak/cpuwho.py` lists the cores used per program, Windows' own processes too. On a PC with 8 GB of RAM and more programs
open than fit, the compression of memory by Windows alone takes 1-2 cores at times.

### Fewer wake-ups and each picture shown once (show build, test)

Two changes over pgo3, both about work that does nothing for the picture. `show/` holds everything (the build keeps two folders, `claude-wake` with
`build.py` and `claude-show` with `patch_window.py`, there called `patch_show.py`; `winshot.py` and `wintest.py` belong there too):

* The drawing helpers (`patch_wake.py`, over lean's `GS_FRONTEND.cpp`): every run of draws woke all eight, and a helper with nothing to do spun before it
  slept. Now a run wakes as many as can work on it, idle ones sleep at once, and strips stopped by the same ring work are passed over instead of
  tried one by one. The launcher sets strips of 16 rows (`PS2X_GS_BAND_SHIFT=4`, was 3), because a triangle is set up again in every strip it touches.
  `PS2X_GS_WAKE=0` = waking and spinning as before.
* The window (`patch_window.py`, over hotgen's `ps2_runtime_fusion.cpp`): it had a 60 Hz clock of its own and drew every picture of the game about twice,
  while the game makes 30 new ones a second in most places. The two clocks drifted against each other, so some pictures stayed for one VBlank and others for
  three. Now the window waits for the VBlank copy of the GS thread, draws when the picture is another one, and otherwise only every 200 ms, at a new size or
  focus, and with the F1 panel open at each input and every 50 ms. `PS2X_SHOW_NEW=0` = as before; `PS2X_PANEL=0` starts without the F1 panel.
* The copy for the window (`patch_show.py`): all 4 MB of video memory at every VBlank, now only the pages the display circuits read. F9 captures still
  hold everything. `PS2X_GS_SNAP_ALL=1` = all of it.

Processor cycles per picture against pgo3, both builds twice in turn in one afternoon (`soak/bldab.py`; GI_01_N, FU_17_U, MS_09_U, HE_07_U): 400 instead of
525 million for all threads together, 24% fewer (17 to 29% per area); vblanks/s the same. The helpers alone give about 16% of it. With the F1 panel off, the old
and the new window loop in the same program, six areas twice: 7.05 instead of 7.37 cores before the smaller copy, 6.5 with it. 92% of the new pictures stay for
exactly two VBlanks (81% before), and the time between two of them is off by 2.2 ms on average instead of 6.2.

80 capture checks: same picture. Checked by hand: movies, menus, F1, larger, smaller, minimised and restored window, closing. Random play on the twelve saves,
200 s each: 0 errors, two short audio underruns on one save, 57.1-60.0 vblanks/s on average per save. The slowest (save 6) repeated with the same input: 59.9, pgo3
59.5 and 59.9. Tour of every sixth area of both discs with other work running beside it: disc 1 39 of 40 areas
reached, 0 errors, 0 audio underruns, 59.75 vblanks/s on average; disc 2 26 of 28 (one jump ended in another area, one could not be tried), 0 errors, 0 underruns,
59.6 on average, IN_00_U at 60. An independent reading of the new waits found no lost wake-up.

The graphics driver has a thread that runs for some 6 ms after every shown picture whatever the program does (`glspin/` shows the same with an empty window),
so showing fewer pictures is what helps there. `soak/thcost.py` lists cores, kernel share and switches per kind of thread, `soak/drvsample.py`
samples the driver's thread from outside, `soak/bldabc.py` compares up to four builds in turn.

A source compiled in another folder loses its part of the compiler profile: the names of its local functions contain a hash of the path. `rename.py` puts the
old mark back into the new object; 97.2% of the recorded code still finds its profile.

Tried and left out: shorter waits in the VU1 worker and the front thread (more work, not less), frame and depth access in whole groups of eight pixels (no
difference), reading the next pixels ahead (2.5% in the drawing alone; only with a new profile).

### Less work in every thread and a new compiler profile (pgo4 build, test)

Over show; `pgo4/` holds the patches and the recording:

* Drawing (`triangles/`, over tlsfit's `GS_CPU_BACKEND.cpp`): half of the drawing in the field is triangles with 8-bit textures. `patch_tight.py` begins and ends their
  rows at the first and last pixel that can be covered (two more on each side before, so a row of four pixels took two groups of eight); an error bound decides when
  that is safe. `patch_texf.py` reads their filtered texels through a palette of floats. 5-8% fewer cycles in a field capture, no clear difference in battles.
  `PS2X_GS_TIGHT=0`, `PS2X_GS_TEXF=0` = as before.
* VU1 (`vu1/patch_swvu.py`, over vu16's `vu_core.cpp`): changed quadwords are listed and written back faster, and only one helper looks for work while the
  others sleep. `PS2X_VU1_LEAN=0` = as before (1 and 2 = one of the two; 4 = the GS front thread helps, no clear gain, off).
* GS thread and window (`front/patch_misc.py`, `window/patch_window.py`): the GS thread sleeps when it is out of commands (`PS2X_GS_IDLE_WAIT=0` = asks again and again
  as before), the shown picture is converted eight pixels at a time (`PS2X_GS_PRESENT_SIMD=0`; `2` = both ways, compared), and a picture that is in the window
  already is not copied again (`PS2X_SHOW_SAME=0`).
* Uploads (`front/patch_chain.py`): ring work that directly follows other ring work is done in the same go, so all drawing threads stop once and not at every piece.
  `PS2X_GS_CHAIN=0` = as before. 4-10% fewer cycles in four of eight battle captures.
* Three small corrections in show's code after the independent reading (`front/patch_swarm.py`): a newer picture behind a waiting one is looked at next, a source other
  than the displayed buffer only counts when it stands in for that buffer, and the helpers are woken once instead of once per strip.

The new profile: `build_pgo4.py train`, `train.py A` and `B` (opening movie, loading, eight areas, the menu and the lava bridge, by the game's own clock, 40 minutes), `replay.py`
(captures, among them a whole field scene, which was missing last time), `merge.py`, `build_pgo4.py use`. 99.8% of the recorded code finds its profile.

Why a changed source lost its profile even with `rename.py`: the linker finds an object's part by the output path that the compiler writes into the object (`/Fo`).
`triangles/samename.py` takes that record and the name mark from the old object. New objects are compiled with `/pathmap` and always to the same place, so later
changes only lose the functions that were changed.

Processor cycles per picture against show, both builds three times in turn (`soak/bldabc.py`; GI_01_N, FU_17_U, MS_09_U, HE_07_U): 343 instead of 390 million
for all threads together, 12% fewer (9 to 20% per area, the 20% partly because other programs were busy during two of show's runs). Drawing threads -14%, VU1 helpers -12%, GS thread and
window -18%, game thread unchanged. The same patches with the old profile gave 6%.

80 capture checks: same picture. 6600 shown pictures converted both ways: no difference. Random play on the twelve saves, 200 s each: 0 errors, 0 audio
underruns, 58.8-60.0 vblanks/s on average per save. Two of them were played again with the same input: the PC had gone to standby during one (60.0 in the repeat), and the other
ran right after that at 55.6 (59.9 in the repeat). Tour of every sixth area, others than for show, and the heaviest ones: disc 1 37 of 40 areas reached, 0 errors, 2 audio
underruns, 59.0 on average; disc 2 29 of 31, 0 errors, 0 underruns, 59.7. The processor was fully loaded by other work and down to about 2 GHz when it was checked, and single
areas fell to 38-49 for some seconds; they have not been tried again on a quiet PC.

`fuzz/` draws the same random triangles with two versions of the CPU backend and compares all of video memory: 1.95 million triangles, no difference, three errors planted
on purpose found within seconds. A direct test of the narrower rows on 423 million left-out pixels: none should have been drawn. Not covered: threads, sprites, lines.

### Draws past the edge of a buffer, and uploads that do not wait (edge build, test)

Over pgo4; `edge/` holds the patches. Order for `GS_FRONTEND.cpp` (from pgo4's): `patch_race`, `patch_skip`, `patch_align`, `patch_adapt`, `patch_default`, `patch_edge`; for
`GS_CPU_BACKEND.cpp`: `patch_rowsprite`, `patch_rowscale`, `patch_rowmode`, `patch_default`, `patch_upload`. Built with `pgo4/build_pgo4.py use name=edge cpu=... front=...`.

* A mistake in the order of drawing (`patch_race.py`): columns past the width of a buffer continue in the memory of the rows below (`PixelStorageTraits::PageId`), which another
  drawing thread draws. The pages a draw, texture or upload reaches there were not counted, so nobody waited for them. A list of draws made for it came out wrong in 290 of 300
  tries before and in none of 200 now. In 20 captures no upload does this and about 0.1% of the draws match the rule; no wrong picture in the game is known to come from it.
  `PS2X_GS_REACH=0` = as before (it also turns off `PS2X_GS_ALIGN`, which relies on it). A single draw that reaches past the width and overlaps itself is still open.
* The exact right edge (`patch_edge.py`): a sprite does not draw the column of its right edge, so one that ends at the width of the buffer does not reach past it. With the margin of
  one pixel, all drawing threads stopped two to three times as often as in pgo4 (save 20). `PS2X_GS_EDGE=0` = with the margin.
* Large uploads (`patch_upload.py`, `latepool.inc`): an upload of 16,384 pixels or more woke seven threads and returned when all seven had reported back, also when the rows were long
  written; a thread without a turn on a busy PC held up all drawing. Now it returns when all rows are written, and a late thread finds nothing left to take. Time per
  upload in replays with twelve busy threads beside them: about half (69 -> 37, 70 -> 35, 125 -> 52, 77 -> 27 microseconds); little difference on a quiet PC.
  `check/stress.cpp`: 1.2 million jobs with random delays, every byte compared, no mistake. `PS2X_GS_UPLOAD_LATE=0` = as before.
* Full-screen copies whose rows are their own rows need no stop of the drawing threads (`patch_align.py`, `PS2X_GS_ALIGN=0`), and blends of weight 0 (the game's fade when nothing is
  faded) are left out (`patch_skip.py`, `PS2X_GS_SKIP_NOTHING=0`).

Off in this build: full-screen sprites drawn by the drawing threads instead of the graphics chip while drawing is behind (`patch_rowsprite.py`, `patch_rowscale.py`,
`patch_adapt.py`; `PS2X_GS_ROW_SPRITE=1`, `2` = always). Save 20 ran at 58.6 and 57.9 vblanks/s with it and at 59.8 without it, but that was measured before `patch_edge.py`, when
every such sprite stopped all drawing threads. With `patch_edge.py` it is faster and on; see the next section.

80 capture checks: same picture. The lists of draws past the width: 800 of 800 runs right. 140 random lists of sprites, 80 of them with sprites that end exactly at the width of
the buffer or one pixel past it: same as one thread. Random play, 200 s each, on six saves of both discs (6, 10, 14 and three of disc 2): 0 errors, 0 audio underruns, 60.0 vblanks/s on
average on every one, never below 58.9. Tour of 25 areas: disc 1 14 of 14 reached, 59.95 on average, disc 2 11 of 11, 59.5 on average (FU_17_A ran at 53 for some seconds), 0 errors
and 0 underruns on both. Speed at normal load is that of pgo4 (save 24 in turns: 60.0 on both); the cycles per picture were not compared in the game, and the gain of the
uploads on a busy PC is only measured in replays.

### Boss moves by the drawing threads, and a cheaper command queue (queue build, test)

Over edge; `queue/` holds the patches. `GS_FRONTEND.cpp`: `patch_queue.py`; `GS_CPU_BACKEND.cpp`: `patch_rowon.py`. Built with `pgo4/build_pgo4.py use name=queue cpu=... front=...`.

* Full-screen effects of heavy boss moves (`patch_rowon.py`): while drawing is more than 25 ms behind, the drawing threads draw them instead of the graphics chip, and nothing has to be
  copied to the chip and back. At other times nothing changes. Final boss, switched on and off every second inside the same fight (`patch_rowab.py`, `check/abpair.py`, three fights):
  7.5% more pictures per second in the slow stretches, faster in 16 of 21 comparisons (neighbouring ones share a turn). Recorded battles, played back twice each
  way at game speed: 16 and 34 of about 480 VBlanks late instead of 136 and 144 on save 20, 20 and 24 instead of 36 and 53 on save 24, same video memory. In the game these two saves ran at 60 with and without it. `PS2X_GS_ROW_SPRITE=0` = off.
* The command queue between the GIF thread and the GS thread (`patch_queue.py`) is a list of reused blocks of 16 commands (was one heap block per command, a cache miss each), a draw is
  built in its place in the queue, and the counters of the start-up log lines stop once the lines are written. Processor cycles in the game against edge, in turns in two areas
  (GI_01_N, FU_17_U): GIF thread 3.8% +-0.5 fewer, whole game 1.0% +-0.3 fewer. `PS2X_GS_FRONT_LEAN=0` = off (blocks of one command, not exactly the old code).
* `record/`: `patch_record.py` writes the drawing commands of a running game with their times to a file (`PS2X_GS_RECORD=<file>`, `PS2X_GS_RECORD_AT` and `PS2X_GS_RECORD_SECS` in seconds; about
  100 MB per second), `recbench.cpp` plays them back flat out or at game speed and compares the video memory with that of the game.
  Set `PS2X_GS_BAND_SHIFT=4` before it starts, as the launchers do: its own default comes too late and triangles are missing.
* What still limits the thunder move of the final boss: drawing, with all eight processor cores busy. A slow picture has about three times the draws and four times the palette loads of
  the others; the largest part, about a third, is large glow triangles with 4-bit textures, already at 10.6 cycles per pixel. No single saving of 5% was found.
* `check/boss.sh` walks from a save into the final boss fight. `check/qtest.cpp` tests the queue alone: 5.4 million commands from up to three threads, all in order, no leak; 11 of 11 planted
  mistakes are found.

80 capture checks: same picture, also with every full-screen sprite drawn by the drawing threads. Lists of draws that depend on their order: 1,600 of 1,600 runs right. Three recorded
battles: same video memory as in the game. 240 random lists of sprites: 239 same as one thread; the one that differs has sprites that read the memory they draw to and never flushes the
texture cache (TEXFLUSH), as in the builds before. The game always does: in 12.2 million draws of three recordings and 20 captures no such draw came without one, and none
that depends on the order went to several threads (`check/gsscan.cpp`). Random play on twelve saves of both discs, 200 s each: 0 errors, 0 audio underruns, 59.8-60.0 vblanks/s on average per save, never below 55.7. Tour of 61
areas with other programs busy beside it: disc 1 36 of 40 reached, 59.8 on average, never below 55, 2 audio underruns; disc 2 18 of 21, 58.8 on average, no underruns; 0 errors on both.
One story scene (IN_03_U) fell to 27 there while other programs used about nine processor cores. Played again with the same input: mostly 60 with dips to 51-56, with and without the boss
move change; with ten busy programs beside it 57 on average with the change and 49 without (one run each, the second with somewhat more load).

### Disc 1 soak test

`soak/soak.ps1` copies a memory card, puts one of the user's saves in it, loads it and presses random buttons
(`soak/mkpad.py`: mostly walking and confirming, some menus) while it samples memory; one line per save with
speed, errors, audio underruns and memory. The 20 disc 1 saves, 4 minutes each (gsupload): no error, freeze or
audio underrun, at most 66 MB of growth in a run; the average speed was 49.5 vblanks/s in the slowest one and 54.6-60 in
the others. The GS frontend and backend, replayed over 44 recorded scenes with AddressSanitizer: no finding, and
the same VRAM. The whole game with the port's drawing, memory, runtime, IOP and
VU code built with AddressSanitizer, random input from three saves for 7 minutes each: no finding but two `strcpy`
calls of the game itself onto overlapping text, which give the right result (172,800 such copies, 0 wrong).
One 40-minute run from a late save (printfix): 59.1 vblanks/s on average, no error or underrun; memory 613 MB after
6 minutes and 633 MB at the end.

`soak/sweep.py` goes through the disc 1 areas one after another (it moves the party with the live probe, then random
input; the area list is not in the repo). All 361 areas on the ownz build: no error; one jump into AP_02_U ended on a
jump to address 0, not seen again in eight more jumps into it on ownz and printfix, and OP_01_U shows no picture after
a forced jump on printfix too, so both are taken as effects of the forced jump. vu16 build in VU1 check mode
(`PS2X_VU1_PAR=2`, every queued run compared with a separate interpreter): 73 areas with HE_07_U, 45 million runs, and
the 20 saves for 150 s each, 24 million runs: 0 runs with other packets, no error. The 20 saves on vu16 for 4 minutes
each: no error or underrun, 58.8 vblanks/s on average (53.0-60 per save), 518-604 MB. `soak2.ps1` (20 saves) and
`sweep.py` wait for their own game to close before they look for one the user started.

Disc 2: `SWEEP_SAVE=<save file>` boots the sweep from another save. From a disc 2 save with `PS2X_START_DISC=2`,
the 167 areas the disc 1 list leaves out (20 area groups of disc 2) on vu16m: 156 reached, 10 turned elsewhere by the
game, 1 not tried (the game stayed in a scene twice), no error, 58.4 vblanks/s on average. The slowest, IN_00_U, runs
at about 44 with the VU1 thread at 100% and the GS thread at 88%; `PS2X_VU1_PAR_THREADS` 2 / 3 (default) / 5 gave
42 / 44 / 30 there. A 57-minute disc 2 session played by hand (disc change with Ctrl+F7): no error, 58.7 on average.

### Freeze fix, window for players and the first release (beta2 build)

- `nullcall/`: an object that is deleted while the battle ring hides draw layers 0-10 stayed in the draw list. The next picture
  called a function at address 0 and the picture froze for good while the music went on. `drawguard.cpp` takes such objects
  out of the lists (`PS2X_DRAW_GUARD=0` = as before, `PS2X_DRAW_GUARD_TEST=<frame>` provokes the fault in the final boss fight).
- `lantern2/`: the entry at `0x514320` (figure that carries a light) had been lost since the thunk-entry build. `entrycheck.py`
  compares every address in the function tables with the entries of the source that is really linked.
- `player/`: picture always 4:3, F11 = full screen, window size chosen for the screen, a line on the picture when the game asks for
  the other disc.

This was the last build linked by hand. From here on `build.py` in the main folder makes the whole program, with the sources in `src/`
and the translators in `tools/`; this folder stays as the diary. The way it was built at first is in `first-build/`.

## Off switches

| Variable | Effect when set to `0` |
|---|---|
| `PS2X_CARD_BACKUP` | No copy of the memory cards at the first card call (safety build) |
| `PS2X_CARD_SAFE` | No cut-off save repair, rename retry, write error or flush, closing does not wait for a save (safety build) |
| `PS2X_ESC_QUIT` | Set to `1`: Esc closes the window again (safety build) |
| `PS2X_VU0_OLD`, `PS2X_FABS_OLD` | Set to `1`: old VU0 macros, old double `fabs`/`floor` (safety build) |
| `PS2X_VU1_PAR` | VU1 drawing programs on the MTVU thread only; `2` = check mode (vu1mt build) |
| `PS2X_GS_OWN_RING` | Feedback draws stop the GS thread again (gsown build) |
| `PS2X_ROBUST_OLD` | Set to `1`: silent close, pad as left when minimized, 255-character texts (robust build) |
| `PS2X_ERROR_BOX` | `[fatal]` line without a message box (robust build) |
| `PS2X_GS_OWNZ_OLD` | Set to `1`: blur and glow sprites on one thread again (ownz build) |
| `PS2X_VU1_PAR_KEYS` | Set to `none`: only the two vu1mt programs on the helper threads (vu16 build) |
| `PS2X_IOP_TIMER_ZR` | IOP timer counter restarts after the compare handler: music too fast (musicfix build) |
| `PS2X_GS_CLUT_FORWARD` | Palette loads after an upload of that palette wait for all queued drawing again (clutring build) |
| `PS2X_GS_CLUT_SKIP` | Palette loads that read nothing wait for all queued drawing again (clutring build) |
| `PS2X_STORE_READBACK` | The album's VIF1 screen readback runs the game's own code again: garbled rings or black screen (albumfix build) |
| `PS2X_STORE_DIRECT` | Screen copies through the runtime stub again (albumfix build) |
| `PS2X_GS_TRI16` | 16-bit textures, fills and uploads pixel by pixel: the shatter at battle start is slower (tri16 build) |
| `PS2X_SCENE_VIDEO` | The game's own player for videos inside scenes: garbled panel in GY_05_U (scenevid build) |
| `PS2X_GS_RING` | Big glow layers read the texture per pixel again (ring build) |
| `PS2X_GS_RING_SKIP` | Transparent parts of glow layers are drawn again (ringskip build) |
| `PS2X_GS_RING_SMALL` | Small glow triangles read the texture per pixel again (ringskip build) |
| `PS2X_HOTGEN` | The hot game functions run as first recompiled (hotgen build) |
| `PS2X_GS_OWN_SPLIT` | Full-screen copies within one buffer on one thread again (ownsplit build) |
| `PS2X_IOP_IRQ_GATE` | IOP interrupts come in while the driver has them off or a handler runs again; `2` = wait only while they are off (irqgate build) |
| `PS2X_THREAD_PRIORITY` | The main threads get the same turns as the drawing helpers and other programs again (prio build) |
| `PS2X_GS_FRAME_REUSE` | A new buffer for every shown picture again (cmdpool build) |
| `PS2X_GS_CMD_POOL` | A new heap block for every queued drawing command again (cmdpool build) |
| `PS2X_GS_DEBUG_HISTORY` | Set to `1` (not `0`): the GS history of the debug panel is recorded again (cmdpool build) |
| `PS2X_MODEL_GUARD` | A search in a model that is not loaded never ends again (nomodel build); nor does animating one (nomodel2) |
| `PS2X_GS_TIGHT` | Triangle rows two pixels wider on each side again (pgo4 build) |
| `PS2X_GS_TEXF` | Filtered 8-bit texels read as before instead of through a palette of floats (pgo4 build) |
| `PS2X_VU1_LEAN` | `0` = old lists of changed quadwords, every VU1 helper looks for work (pgo4 build) |
| `PS2X_GS_IDLE_WAIT` | The GS thread asks for commands again and again instead of sleeping (pgo4 build) |
| `PS2X_GS_PRESENT_SIMD` | Shown picture converted by the CPU backend again; `2` = both ways, compared (pgo4 build) |
| `PS2X_SHOW_SAME` | An unchanged picture is copied and compared again (pgo4 build) |
| `PS2X_GS_CHAIN` | Uploads that follow each other done one at a time again (pgo4 build) |
| `PS2X_GS_REACH` | Draws past the width of a buffer are not waited for again; also turns off `PS2X_GS_ALIGN` (edge build) |
| `PS2X_GS_EDGE` | A sprite that ends at the width of its buffer counts as reaching past it (edge build) |
| `PS2X_GS_UPLOAD_LATE` | A large upload returns when all its threads have reported back again (edge build) |
| `PS2X_GS_ALIGN` | Full-screen copies stop all drawing threads again (edge build) |
| `PS2X_GS_SKIP_NOTHING` | Blends of weight 0 are drawn again (edge build) |
| `PS2X_GS_ROW_SPRITE` | Full-screen sprites always by the graphics chip; `1` = by the drawing threads while drawing is behind (on from the queue build, off in edge); `2` = always |
| `PS2X_GS_FRONT_LEAN` | Draws are copied into the command queue, one block each (queue build) |
| `PS2X_GS_WAKE` | Every run of draws wakes all drawing helpers, and they spin before they sleep (show build) |
| `PS2X_SHOW_NEW` | The window draws on its own 60 Hz clock again (show build) |
| `PS2X_GS_SNAP_ALL` | `1` = all of video memory copied for the window at every VBlank, as before (show build) |
| `PS2X_PANEL` | `0` = start without the F1 panel; F1 opens it (show build) |
| `PS2X_DMA_POOL_AGE` | Seconds until an unused transfer buffer is given back (30); `0` = never, as before (bufage build) |
| `PS2X_GS_LEAN` | Palettes read from their upload at every load, commands not fetched ahead, the draw state compared at every use again (lean build) |
| `PS2X_GS_PRESENT_FAST` | The shown picture is read pixel by pixel from a second copy again (presfast build) |
| `PS2X_ANIM_NATIVE` | Animated values set by name in the game's own code; `2` = check mode (animname build) |
| `PS2X_MUSIC_STOP_TIMEOUT` | A music stop without a reply waits for ever: white or black screen after a battle (musicfade build) |
| `PS2X_GUEST_HEAP_INDEX` | Guest malloc walks all blocks again; `2` = check mode (gamefast build) |
| `PS2X_FAST_DISPATCH` | Every guest call takes the long path again (gamefast build) |
| `PS2X_IOP_QUIET` | The IOP step always takes the long path (gamefast build) |
| `PS2X_VU1_PAR_ORDER` | Queued VU1 runs finish in any order and are never run again: wrong packets in HE_07_U (vu16 build) |
| `PS2X_GS_CSR_REV` | GS reports revision 0 again (game clock 4.5 times fast) |
| `PS2X_EE_TIMER_REALTIME` | Timer 0 follows emulated time only |
| `PS2X_VU1_AOT` | Translated VU1 programs off |
| `PS2X_VU1_FAST` | Original VU1 register model |
| `PS2X_MTVU` | VU1 back on the game thread |
| `PS2X_GSFRONT` | GS packets processed on the VU1 worker again (gsfront build) |
| `PS2X_SHC_ATTACK_RECOVERY` | Attack-stall recovery off |
| `PS2X_SHC_SHATTER_SIGNAL` | Shatter fix off (shatter-fix build) |
| `PS2X_SHC_SYNCPATH_NOWAIT` | Battle speed-up off (syncpath build) |
| `PS2X_GS_FASTRAST` | Fast rasteriser paths off (gsraster build) |
| `PS2X_GY_RETURN_FIX` | Graveyard return fix off (exitloop build) |
| `PS2X_GY_SEAM` | Floor seam tolerance off; Graveyard sends Yuri back to AZ again (gyseam build) |
| `PS2X_AUDIO_STRETCH` | Old sound output, with gaps when the game is slow (audio build) |
| `PS2X_AUDIO_SMOOTH` | Music tempo follows every swing of the game speed again (smooth build) |
| `PS2X_FLIP_QUEUE` | The window shows only the newest vblank snapshot again, so frames can be lost (steady build) |
| `PS2X_VU1_REG` | Translated VU1 programs with all their flag work again (vu1reg build) |
| `PS2X_IOP_FAST_RET` | Every IOP `jr ra` through `step()`, old import decode and name compare (iopret build; `2` = check mode) |
| `PS2X_IOP_VOICE_SKIP` | Sound driver voice, slot and channel loops run every pass (iopvoice build; `2` = check mode) |
| `PS2X_IOP_SCAN3`, `PS2X_IOP_PROF` | The sound driver's third channel scan tests every channel; no `[iop-prof]` log line (scan3 build) |
| `PS2X_GS_RING_OPS` | The GS thread waits for the helpers before clashing uploads, GPU sprites and snapshots again (gsupload build) |
| `PS2X_GS_PAL_CACHE` | Palettes are decoded again for every triangle and row strip (gsupload build) |
| `PS2X_LOG_ASYNC` | Log lines are written to disk by the thread that logs them (logasync build) |
| `PS2X_IOP_AOT` | The sound driver is interpreted again (iopaot build) |
| `PS2X_VU1_ALL` | The 34 VU1 programs translated ahead of time run in the interpreter again (vu1all build) |
| `PS2X_VIF_IMAGE_BUF` | Each texture-upload piece is built in a new zero-filled vector again (vifimg build; `2` = check mode) |
| `PS2X_VU1_LAZY_RESET` | Every VU1 run clears the interpreter timing arrays again (vu1reset build; `2` = check mode) |
| `PS2X_IOP_RESOLVE_CACHE` | IOP guest library lookups walk every export table again (iopcalls build; `2` = check mode) |
| `PS2X_IOP_IOSTEP` | The instruction ending an IOP fast batch goes round `runCpu`'s loop first again (iopcalls build; `2` = check mode) |
| `PS2X_IOP_FIO_POLL_US` | The game's file module polls for commands every 100 us again (fiopoll build) |
| `PS2X_GIF_DIRECT` | Every GS packet is copied into the GIF arbiter's queue again (gifdirect build; `2` = check mode) |
| `PS2X_SCHED_LITE` | EE scheduler event passes take the lock, clock and deque every time again (schedlite build; `2` = check mode) |
| `PS2X_SPU2_BATCH` | Silent SPU2 voices step once per output sample again (spu2batch build; `2` = check mode) |
| `PS2X_SPU2_REF` | `spu2()` goes through its function-local static on every call again (spu2ref build) |
| `PS2X_GUEST_HEAP_HINT` | Guest malloc walks from block 0 again (heaphint build; `2` = check mode) |
| `PS2X_IOP_LIB_ID` | IOP import calls compare the library name with up to 22 names again (libid build; `2` = check mode) |
| `PS2X_DMA_RUN` | Chain DMA copies each tag and payload piece with its own call again (dmarun build; `2` = check mode) |
| `PS2X_HOT_STATICS` | Hot-path settings (dispatcher, checkpoints, IOP steps) read through their function-local statics on every call (hotstatic build) |
| `PS2X_DISPATCH_ONE_LOOKUP` | Guest calls check their target with `hasFunction()` and fetch it again with `lookupFunction()` (onelookup build; `2` = check mode) |
| `PS2X_SPU2_SILENT` | Released SPU2 voices step one sample position at a time (spu2silent build; `2` = check mode, `3` = alternate and time) |
| `PS2X_IOP_FAST2` | IOP fast path batches in the old per-instruction loop (iopfast2 build; `2` = check mode, `3` = alternate and time) |
| `PS2X_SHC_IDLE_SKIP` | Vblank-wait idle skip off (fast build) |
| `PS2X_EE_TIMER_BATCH` | EE timers updated at every checkpoint again (fast build) |
| `PS2X_SHC_IDLE_SKIP2` | Flip-wait idle skip at 0x40A2D0 off (idle2 build) |
| `PS2X_EE_TIMER_FAST` | Old EE timer update arithmetic (eetimer2 build) |
| `PS2X_SHC_ATTACK_RECOVERY_LIST` | Attack-stall recovery needs an empty effect list again (fusion558 build) |
| `PS2X_GS_ASYNC` | GS thread draws its own share and waits for the helpers again (gsasync2 build) |
| `PS2X_SHC_ATTACK_RECOVERY_SPELL` | Attack-stall recovery ignores spells (flags 0x61) again (spellstall build) |
| `PS2X_VIF_UNPACK_FAST` | Old UNPACK lane loop (fast build) |
| `PS2X_GS_TITLE_FAST` | Single-threaded palette uploads and table texel reads again (gstitle build) |
| `PS2X_GS_T4_FAST` | T4HH/T4HL textures read through `SampleTexture` again (titlesimd build) |
| `PS2X_GS_SIMD_TRI` | Triangles filled one pixel at a time again (titlesimd build) |
| `PS2X_VIF_BULK` | VIF1 UNPACK vector by vector again (speedpack and vifbulk builds) |
| `PS2X_VU1_KICK_BULK` | XGKICK catch-up one VU cycle at a time again (speedpack and kickbulk builds) |
| `PS2X_DMA_POOL` | DMA buffers for the VU1/GIF worker allocated per transfer again (speedpack and dmapool builds) |
| `PS2X_SPU2_LOCK_SKIP` | SPU2 mutex taken at every EE checkpoint again (gtlite build) |
| `PS2X_PROBE_STAT_MS` | `0` = live probe reads `probe.txt`'s timestamp at every guest frame again (gtlite build; default 250 ms) |
| `PS2X_PAD_SQUARE` | `0` = old stick conversion, round range per axis (stickfix build) |
| `PS2X_PAD_RUMBLE` | `0` = no controller vibration (rumble build) |
| `PS2X_PAD_RUMBLE_SCALE` | Vibration strength in percent, default 100 (rumble build) |
| `PS2X_PAD_RUMBLE_HID` | `0` = no direct vibration for DualShock 4 / DualSense, XInput pads only (dsrumble build) |
| `PS2X_PAD_RUMBLE_BT` | `1` = also vibrate DualShock 4 / DualSense on Bluetooth (dsrumble build; can stop the buttons working) |
| `PS2X_START_DISC` | `2` = start on disc 2 (discswap build; Ctrl+F7 changes discs) |
| `PS2X_IOP_CD_GATE` | CD completion callbacks run 128 IOP cycles after the command again (cdseek build) |
| `PS2X_GS_REAP` | `0` = the GS thread frees finished command batches itself (gsbattle build) |
| `PS2X_GS_CLUT_FAST` | `0` = old CLUT load, entry addresses computed every time (gsbattle build) |
| `PS2X_GS_UPLOAD_PAR_MIN` | Pixels from which palette-format uploads use several threads, default 16384; `65536` = old (gsbattle build) |
| `PS2X_GS_FOOT_CACHE` | `0` = draw page footprints computed for every draw (gsbattle build) |
| `PS2X_GS_GPU_MIN_PIXELS` | Sprites under this many pixels are drawn by the CPU; default 65536 in the gsbattle build (was 0); `0` = all sprites on the GPU |
| `PS2X_GUEST_HEAP_FAST` | `0` = old guest free and allocation; `2` = checked mode (heapfast build) |
| `PS2X_EE_TIMER_FLAG_CACHE` | EE timer option switches asked through the old functions every time (heapfast build) |
| `PS2X_GIF_POOL` | GIF packet buffers allocated for every packet again (gifpool build) |
| `PS2X_EE_TIMER_RT_SMOOTH` | Timer 0 pacing follows each 100 ms window as measured again (rtsmooth build; 1-6 = averaging shift, default 2) |
| `PS2X_GS_SPRITE_TAB` | Sprite texels worked out per pixel again (menusprite build) |
| `PS2X_GS_FENCE_STEAL` | GS thread only waits for the draw helpers at fences (menusprite build) |
| `PS2X_PRESENT_NOWAIT` | Screen waits for the GS state lock even while the GS feeder sleeps holding it (present build) |
| `PS2X_IOP_SCAN_SKIP` | Sound driver channel scans run every channel again; `2` = check mode (iopscan build) |
| `PS2X_GS_SHARD_SPLIT` | Draws that seem to read their own target always drawn on the GS thread again (shardsplit build) |
| `PS2X_CD_IMAGE_2`, `PS2X_CD_ROOT_2` | Disc 2 image and extracted folder if not next to disc 1's (discswap build) |
| `PS2X_IOP_FAST` | Old IOP interpreter loop without the fast path (iopfast build; `PS2X_IOP_FAST_CHECK=1` compares both) |
| `PS2X_IOP_TRIM` | Old per-instruction IOP interpreter loop (speedpack and ioptrim builds) |
| `PS2X_GS_SNAP_SLOTS` | One VBlank snapshot buffer again (speedpack and vsyncsnap builds; `PS2X_GS_SNAP_PAR=0` = one-thread copy) |
| `PS2X_GS_UPLOAD_SIMD` | T4HL/T4HH/T8H uploads one pixel at a time again (speedpack and t4upload builds) |
| `PS2X_PRESENT_FIELDS` | Set to `1` (not `0`): interlaced output shown per field again, half the lines (gstitle build) |
| `PS2X_GSDUMP_HISTORY` | Not an off switch: number of flips F9 keeps (2 = the old two-flip history; 0 = no history, fast build only) |
