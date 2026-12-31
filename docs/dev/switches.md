# Switches

All environment variables that the program reads (state: 2026-12-31, 259 names, collected from the code). To collect them again, search `src`, `tools` for `"PS2X_`.

How to read the tables:

- **on** = active when the variable is not set; set it to `0` to turn it off. **off** = not active; the value that turns it on is given.
- `0 / 2` = `0` turns it off, `2` does the work in both ways and compares them (slow, for tests; differences are written to the log).
- "Launcher" = value that `release/launcher/src/launcher.cpp` sets for players. **It differs from the code default in some places**, so a program started without the launcher behaves differently.
- Most switches are read once at the start and write one line to the log. Changing them needs a new start.
- For players: lines `NAME=value` in the part `[env]` of `settings.ini` win over the launcher's values. An empty value removes the variable.

## Values where launcher and code differ

| Switch | Code | Launcher |
|---|---|---|
| `PS2X_GS_WORKERS` | logical cores - 2, at least 1, at most 4 | half the logical cores, 2 to 8 |
| `PS2X_GS_BAND_SHIFT` | 2 (strips of 4 rows) | 4 (strips of 16 rows) |
| `PS2X_GS_QUEUE` | 256 | 512 |
| `PS2X_GS_QUEUE_FORCE` | not set | 4096 |
| `PS2X_GS_SMALL_RUN_PIXELS` | 0 | 2048 |
| `PS2X_GS_VULKAN` | not set: no graphics chip | `amd` |
| `PS2X_GS_VULKAN_BATCH` | not set | 0 |
| `PS2X_FRAME_PACE` | on | 0 |
| `PS2X_EE_TIMER_REALTIME` | on | 0 |
| `PS2X_AUDIO_TARGET_MS` | 250 | 180 |
| `PS2X_GSDUMP_HISTORY` | 90 pictures when `PS2X_GSDUMP` is set | 0 |
| `PS2X_PANEL` | panel can be opened | `never` |
| `PS2X_WINDOW` | not set | `auto` |

It also sets `PS2X_GS_THREAD=1`, `PS2X_IOP_TIMER_KEEP=1`, `PS2X_ZONE_LOG=0` (the code defaults) and turns on the log lines `PS2X_AUDIO_STATS`, `PS2X_FRAME_RATE_LOG`, `PS2X_GS_PARSTATS`, `PS2X_MUSIC_STOP_LOG`.

## Paths, discs, cards

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_CD_IMAGE` | none | image of disc 1; needed |
| `PS2X_CD_IMAGE_2` | path of disc 1 with "Disc 1" replaced by "Disc 2" | image of disc 2 |
| `PS2X_CD_ROOT_2` | folder of disc 1 with "disc1" replaced by "disc2" | folder with the program files of disc 2 |
| `PS2X_START_DISC` | 1 | `2` = start with disc 2 in the drive |
| `PS2X_DISC_SWAP_FILE` | none | text file that changes the disc while running: `1`, `2`, or `force 2` (also when the game does not ask) |
| `PS2X_VULKAN_MC_ROOT` | none | folder of memory card 1 (`...\mc0`); card 2 is `mc1` beside it. Set it always. The name has only historical reasons |
| `PS2X_CARD_SAFE` | on | repairs a save that was cut off, tries renames again, reports write errors, closing waits for a save |
| `PS2X_CARD_BACKUP` | on | copies the cards to `card-backups` at the first use when they changed; never deletes copies |

## Window and speed of the picture

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_WINDOW` | none | height of the picture in pixels, or `auto` |
| `PS2X_FULLSCREEN` | off (`1`) | start in full screen; F11 changes it |
| `PS2X_ASPECT` | on | 4:3 as on a TV; `0` = one to one |
| `PS2X_SMOOTH` | on | smooth scaling |
| `PS2X_PANEL` | on | F1 debug panel; `0` = hidden until F1, `never` = none |
| `PS2X_ESC_QUIT` | off (`1`) | Esc closes the window |
| `PS2X_ERROR_BOX` | on | message box for a fatal error; `0` = log only |
| `PS2X_ROBUST_OLD` | off (`1`) | old handling of close, minimised window and long texts |
| `PS2X_FRAME_PACE` | on | extra wait in the window loop |
| `PS2X_SHOW_NEW` | on | window draws when a new picture is ready; `0` = its own 60 Hz clock |
| `PS2X_SHOW_SAME` | on | a picture that is already in the window is not copied again |
| `PS2X_FLIP_QUEUE` | on | every picture of the game is shown in order; `0` = only the newest |
| `PS2X_PRESENT_NOWAIT` | on | showing does not wait for a GS lock |
| `PS2X_PRESENT_LOCKED` | on | display registers are read under the lock |
| `PS2X_PRESENT_FIELDS` | off (`1`) | interlaced modes field by field |
| `PS2X_BLACK_FALLBACK` | off (`1`) | when the shown picture is black, look for another buffer (old help for debugging) |
| `PS2X_VBLANK_MAX_DEBT` | 2 | late VBlanks that may be caught up; `0` = all (game runs fast after a slow scene) |
| `PS2X_VBLANK_MAX_DEBT_US` | none | the same limit in microseconds |
| `PS2X_PACE` | off (`1`) | speed rises slowly after a slow scene |
| `PS2X_PACE_RISE`, `PS2X_PACE_HOLD_MS` | 10, 1000 | VBlanks per second gained per second; wait before that |

## Controller

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_PAD_SQUARE` | on | stick range stretched to a square, so that diagonals run |
| `PS2X_PAD_RUMBLE` | on | vibration |
| `PS2X_PAD_RUMBLE_SCALE` | 100 | strength in percent |
| `PS2X_PAD_RUMBLE_HID` | on | vibration of Sony pads by their own protocol; `0` = XInput only |
| `PS2X_PAD_RUMBLE_BT` | off (`1`) | Sony pads on Bluetooth too. The buttons then stop working until the pad connects again |
| `PS2X_PAD_SCRIPT` | none | text file with button presses, read again when it changes; see `pad_script.h` |

## Fixes for the game

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_SHC_ATTACK_RECOVERY` | on | gives the missing last hit when an attack hangs |
| `PS2X_SHC_ATTACK_RECOVERY_LIST` | on | also with an effect still attached |
| `PS2X_SHC_ATTACK_RECOVERY_SPELL` | on | also for spells |
| `PS2X_SHC_SHATTER_SIGNAL` | on | glass shatter ends properly |
| `PS2X_GY_SEAM` | on | tolerance at floor edges (read in the translated code) |
| `PS2X_GY_RETURN_FIX` | on | way out of the Graveyard |
| `PS2X_STORE_DIRECT` | on | screen copies done directly |
| `PS2X_STORE_READBACK` | on | album photo done directly |
| `PS2X_SCENE_VIDEO` | on | small videos in scenes |
| `PS2X_MUSIC_STOP_TIMEOUT` | 90 | pictures to wait for a lost reply to a music stop; `0` = for ever |
| `PS2X_MODEL_GUARD` | on | search in an empty model ends |
| `PS2X_DRAW_GUARD` | on | deleted objects are taken out of the draw lists |
| `PS2X_PRINTF_OLD`, `PS2X_FABS_OLD`, `PS2X_VU0_OLD` | off (`1`) | old number printing, old `fabs`/`floor`, old VU0 macros |

## Game thread and kernel

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_HOTGEN` | on | second, faster translation of the hot functions |
| `PS2X_ANIM_NATIVE` | on, 0 / 2 | animated values by name in C++ |
| `PS2X_SHC_SYNCPATH_NOWAIT` | on | `sceGsSyncPath` does not wait for the VU1 worker |
| `PS2X_SHC_IDLE_SKIP`, `PS2X_SHC_IDLE_SKIP2` | 16384 | cycles that one round of the two waits for the picture change counts; `0` = off. The second is read in the translated code |
| `PS2X_DISPATCH_ONE_LOOKUP` | on, 0 / 2 | one table lookup per call |
| `PS2X_FAST_DISPATCH` | on | short path for calls |
| `PS2X_HOT_STATICS` | on | settings in hot code read once |
| `PS2X_GUEST_HEAP_FAST` | on, 0 / 2 | faster `free` |
| `PS2X_GUEST_HEAP_HINT` | on, 0 / 2 | shorter search in `malloc` |
| `PS2X_GUEST_HEAP_INDEX` | on, 0 / 2 | index of free blocks |
| `PS2X_SCHED_LITE` | on, 0 / 2 | event passes without work are left out |
| `PS2X_THREAD_PRIORITY` | 2; 0 with fewer than 8 logical cores | priority of the main threads (0 - 2) |
| `PS2X_EE_TIMER_BATCH`, `PS2X_EE_TIMER_FAST`, `PS2X_EE_TIMER_FLAG_CACHE` | on | cheaper timers |
| `PS2X_EE_TIMER_REALTIME` | on | game clock follows real time while the game is slow; `0` = the game's own time |
| `PS2X_EE_TIMER_RT_SMOOTH` | 2 | how smoothly it does so (0 - 6) |
| `PS2X_GS_CSR_REV` | on | GS revision of a real console; `0` = clock 4.5 times too fast |
| `PS2X_DMA_RUN` | on, 0 / 2 | copies of neighbouring pieces in one go |
| `PS2X_DMA_POOL` | on | transfer buffers used again |
| `PS2X_DMA_POOL_AGE` | 30 | seconds until an unused buffer is given back; `0` = never |

## VIF1, VU1, GIF

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_MTVU` | on | VU1 on its own thread |
| `PS2X_MTVU_STRICT` | off (`1`) | the game waits more often for that thread |
| `PS2X_MTVU_AHEAD` | 2 | VBlank marks the game may be ahead (1 - 8) |
| `PS2X_MTVU_PRIORITY` | none | priority of that thread by hand |
| `PS2X_GSFRONT` | on | GIF packets on their own thread |
| `PS2X_GSFRONT_AHEAD` | 1 | marks the VU1 worker may be ahead of it (1 - 8) |
| `PS2X_VIF_CARRY`, `PS2X_VIF_CARRY_DIRECT`, `PS2X_GIF_CARRY` | on | commands and packets split over two transfers are put together |
| `PS2X_VIF_BULK` | on | unpack of many rows in one go |
| `PS2X_VIF_BULK_CHECK` | off (`1`) | compare it |
| `PS2X_VIF_UNPACK_FAST` | on | faster unpack |
| `PS2X_VIF_IMAGE_BUF` | on, 0 / 2 | one buffer for texture uploads |
| `PS2X_GIF_POOL` | on | packet buffers used again |
| `PS2X_GIF_DIRECT` | on, 0 / 2 | packets without an extra copy |
| `PS2X_VU1_AOT` | on | translated VU1 programs; `0` = interpreter |
| `PS2X_VU1_ALL` | on | all programs; `0` = only those found first (read in the generated code) |
| `PS2X_VU1_REG` | on | variants with less flag work (read in the generated code) |
| `PS2X_VU1_FAST` | on | faster interpreter |
| `PS2X_VU_COMMIT_GATE` | on | pipeline results looked at only when due |
| `PS2X_VU1_KICK_BULK` | on | packets copied out in one go |
| `PS2X_VU1_LAZY_RESET` | on, 0 / 2 | timing arrays cleared only when needed |
| `PS2X_VU1_PAR` | on, 0 / 2 | drawing programs on helper threads |
| `PS2X_VU1_PAR_THREADS` | 3 | their number (1 - 6). More was slower |
| `PS2X_VU1_PAR_KEYS` | two programs | more programs for the helpers; `none` = only the first two |
| `PS2X_VU1_PAR_ORDER` | on, 0 / 2 | results in the right order. `0` gives wrong packets in HE_07_U |
| `PS2X_VU1_LEAN` | 3 | sum of 1 = faster lists of changed memory, 2 = only one helper looks for work, 4 = the GS front thread helps; `0` = off |

## Drawing

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_GS_THREAD` | on | GS thread |
| `PS2X_GS_WORKERS` | see above | drawing threads |
| `PS2X_GS_BAND_SHIFT` | see above | rows per strip = 2 to this power. **Set 4 before the start of any test program too** |
| `PS2X_GS_QUEUE`, `PS2X_GS_QUEUE_FORCE` | see above | length of the command queue; the second wins |
| `PS2X_GS_SMALL_RUN_PIXELS` | see above | smaller runs are drawn by the GS thread itself |
| `PS2X_GS_ASYNC` | on | GS thread does not wait for the helpers after each run |
| `PS2X_GS_ASYNC_DEFER` | on | waits come as late as possible |
| `PS2X_GS_VULKAN` | none | `amd` = large sprites on an AMD graphics chip; other chips are not used |
| `PS2X_GS_VULKAN_BATCH` | many | sprites per job of the graphics chip: `0` = one at a time (launcher), anything else = up to a fixed limit |
| `PS2X_GS_GPU_MIN_PIXELS` | 65536 | smallest sprite for the graphics chip |
| `PS2X_GS_ROW_SPRITE` | 1 | full-screen sprites: `0` = graphics chip, `1` = drawing threads while drawing is late, `2` = always drawing threads, `3` = at random (test) |
| `PS2X_GS_LATE_MS`, `PS2X_GS_LATE_HOLD_MS` | 25, 250 | when drawing counts as late, and for how long |
| `PS2X_GS_FASTRAST` | on | fast rasteriser |
| `PS2X_GS_SIMD_TRI` | on | triangles 8 pixels at a time |
| `PS2X_GS_TRI16` | on | the same for 16-bit textures and targets |
| `PS2X_GS_TITLE_FAST` | on | textures with 4-bit palette in the alpha part |
| `PS2X_GS_T4_FAST`, `PS2X_GS_SPRITE_TAB` | on | 4-bit textures, tables for sprites |
| `PS2X_GS_TEXF` | on | filtered 8-bit textures with a palette of floats |
| `PS2X_GS_TIGHT` | on | narrower triangle rows |
| `PS2X_GS_RING`, `PS2X_GS_RING_SMALL` | on, 64 | big and small glow triangles; `0` = off |
| `PS2X_GS_RING_SKIP` | on | transparent parts of glow layers left out |
| `PS2X_GS_SKIP_NOTHING` | on | blends without effect left out |
| `PS2X_GS_EARLY_DEPTH`, `PS2X_RASTER_SPAN` | on | early depth test, whole rows |
| `PS2X_GS_PAL_CACHE` | on | palette decoded once per run |
| `PS2X_GS_CLUT_FAST` | 1 | palette loads: `0` = old, `2` = without a page copy |
| `PS2X_GS_CLUT_FORWARD` | on | palette taken from its upload, without a wait |
| `PS2X_GS_CLUT_SKIP` | on | palette loads that load nothing do not wait |
| `PS2X_GS_UPLOAD_SIMD` | on | fast uploads |
| `PS2X_GS_UPLOAD_PAR_MIN` | 16384 | pixels from which several threads write an upload |
| `PS2X_GS_UPLOAD_LATE` | on | large uploads return when all rows are written |
| `PS2X_GS_TRANSFER_CACHE` | on | transfer settings kept |
| `PS2X_GS_RING_OPS` | on | uploads, GPU sprites and snapshots in the helpers' ring |
| `PS2X_GS_CHAIN` | on | ring jobs that follow each other in one stop |
| `PS2X_GS_OWN_RING` | on | draws that read their own target in the ring |
| `PS2X_GS_SHARD_SPLIT` | on | such draws on the helpers where pages allow it |
| `PS2X_GS_OWN_SPLIT` | on | full-screen copies on all threads |
| `PS2X_GS_OWNPAR`, `PS2X_GS_OWNPAR_MIN` | as `GS_WORKERS`, 2048 | threads and smallest size for blur sprites |
| `PS2X_GS_OWNZ_OLD` | off (`1`) | blur sprites on one thread as before |
| `PS2X_GS_ALIGN` | on | copies that go row by row need no stop |
| `PS2X_GS_REACH` | 7 | pages past the width of a buffer are waited for: 1 / 2 / 4 = parts of the rule, `0` = off (also turns off `GS_ALIGN`) |
| `PS2X_GS_EDGE` | on | exact right edge of sprites |
| `PS2X_GS_FOOT_CACHE` | on | page lists of draws used again |
| `PS2X_GS_FENCE_STEAL` | on | GS thread helps while it waits |
| `PS2X_GS_WAKE` | on | wake only as many helpers as needed |
| `PS2X_GS_IDLE_WAIT` | on | GS thread sleeps without work |
| `PS2X_GS_RING_WAIT` | off (`1`) | helpers wait in the ring |
| `PS2X_GS_RING_FREE` | 4 | free places before a full ring takes more (1 - 32) |
| `PS2X_GS_SPIN`, `PS2X_GS_BLOCK_SPIN`, `PS2X_GS_FENCE_SPIN`, `PS2X_GS_IDLE_SPIN` | 0, 0, 8, 0 | tries before a thread sleeps |
| `PS2X_GS_CMD_POOL`, `PS2X_GS_FRAME_REUSE` | on | commands and pictures use memory again |
| `PS2X_GS_LEAN`, `PS2X_GS_FRONT_LEAN` | on | less bookkeeping; draws built in the queue |
| `PS2X_GS_REAP` | on | memory freed on another thread |
| `PS2X_GS_VSYNC_PRESENT` | on | snapshot at VBlank |
| `PS2X_GS_SNAP_SLOTS`, `PS2X_GS_SNAP_PAR` | on | three snapshot buffers; copied by several threads |
| `PS2X_GS_SNAP_ALL` | off (`1`) | snapshot of all video memory |
| `PS2X_GS_PRESENT_FAST` | on | shown picture read by rows |
| `PS2X_GS_PRESENT_SIMD` | on, 0 / 2 | the same 8 pixels at a time |

## Sound processor and sound

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_SPU2` | on | sound chip |
| `PS2X_SPU2_ADMA` | on | streamed sound |
| `PS2X_SPU2_REALTIME` | off (any value) | voices run in real time; speech repeats when the game is slow |
| `PS2X_SPU2_LOCK_SKIP`, `PS2X_SPU2_REF` | on | less locking |
| `PS2X_SPU2_SILENT` | on, 0 / 2 / 3 | silent voices in one step; `3` = timed |
| `PS2X_SPU2_BATCH` | on, 0 / 2 | silent voices once per mix |
| `PS2X_AUDIO_STRETCH` | on | sound stretched when the game is slow; `0` = gaps |
| `PS2X_AUDIO_SMOOTH` | on | tempo changes slowly |
| `PS2X_AUDIO_SMOOTH_SEC`, `PS2X_AUDIO_SMOOTH_SLEW` | 1.5, 0.5 | seconds looked at; largest change of tempo per second |
| `PS2X_AUDIO_TARGET_MS` | 250 (150 without smooth) | sound kept ready (60 - 500). Less = nearer to the picture, more gaps |
| `PS2X_IOP_IRQ_GATE` | 1 | interrupts wait while the driver has them off or a handler runs; `2` = only while off, `0` = old |
| `PS2X_IOP_CD_GATE` | on | disc callback waits until the caller is ready |
| `PS2X_IOP_TIMER_ZR` | on | counter starts again before the handler |
| `PS2X_IOP_TIMER_KEEP` | on | timer goes on after a handler that did not finish |
| `PS2X_IOP_TIMER_BUDGET` | 20000000 | steps a timer handler may take |
| `PS2X_IOP_FIO_POLL_US` | 1000 | how often the file module looks for work; `0` = the game's 100 |
| `PS2X_IOP_SYNC` | 1 | IOP cycles between two looks at the hardware |
| `PS2X_IOP_AOT` | on, 0 / 3 | translated sound driver; `3` = timed |
| `PS2X_IOP_FAST` | on | fast interpreter path |
| `PS2X_IOP_FAST_CHECK` | off (`1`) | compare it |
| `PS2X_IOP_FAST2` | on, 0 / 2 / 3 | faster loop; turned off by other checks |
| `PS2X_IOP_FAST_RET`, `PS2X_IOP_LIB_ID`, `PS2X_IOP_RESOLVE_CACHE`, `PS2X_IOP_IOSTEP` | on, 0 / 2 | cheaper returns, library calls and hardware steps |
| `PS2X_IOP_VOICE_SKIP`, `PS2X_IOP_SCAN_SKIP` | on, 0 / 2 | loops over unused voices and channels skipped |
| `PS2X_IOP_SCAN3` | on | the third channel loop |
| `PS2X_IOP_TRIM` | on | lighter interpreter; `0` also turns off `IOP_FAST` |
| `PS2X_IOP_IDLE_SKIP`, `PS2X_IOP_QUIET` | on | idle IOP skipped, short step when nothing is due |

## Log and diagnosis

| Switch | Default | Meaning |
|---|---|---|
| `PS2X_LOG_ASYNC` | on | log written by its own thread |
| `PS2X_FRAME_RATE_LOG` | off (any value) | `[frame:rate]` |
| `PS2X_FRAMESTATS` | off (any value) | numbers for each picture |
| `PS2X_AUDIO_STATS` | off (`1`) | `[audio]`, `[spu2]` |
| `PS2X_GS_PARSTATS` | off (any value) | `[gs:par]` |
| `PS2X_GS_PARDEBUG`, `PS2X_GS_SHARDDEBUG`, `PS2X_GS_OWNZ_DEBUG` | off (any value) | details of the order of draws |
| `PS2X_GS_SIMD_STATS` | off (`1`) | which triangles take which path |
| `PS2X_GS_CLUT_CHECK` | off (`1`) | palettes loaded both ways, compared |
| `PS2X_GS_DEBUG_HISTORY` | off (`1`) | recent GS events for F1 and the capture's text file |
| `PS2X_MUSIC_STOP_LOG` | off (`1`) | replies of the sound driver |
| `PS2X_ANIM_STATS` | off (`1`) | counts of animated values |
| `PS2X_ZONE_LOG` | off (`1`) | regions and scripts in the field; slows calls down |
| `PS2X_IOP_PROF` | on | `[iop-prof]` |
| `PS2X_EE_TIMER_DEBUG`, `PS2X_SPU2DIAG` | off (any value) | details of clock and sound chip |
| `PS2X_SHC_SHATTER_TRACE` | off | steps of the shatter effect |
| `PS2X_SIFDIAG` | off (`1`) | `[run:tick]`, threads, semaphores, tasks: for hangs at the start |
| `PS2X_FNTRACE` | off (`1`) | trace of calls. **Most translated functions are compiled without it** (`nolog.h`) |
| `PS2X_PROFILE` | none | file for the sampling profiler; offsets belong to `SHC.map` |
| `PS2X_PROBE_FILE`, `PS2X_PROBE_LOG` | none, `probe.log` | live probe ([README.md](README.md)) |
| `PS2X_PROBE_STAT_MS` | 250 | how often the probe looks whether its file changed |
| `PS2X_WATCH` | none | `<address>,<length>` in hex: who writes there |
| `PS2X_WATCH_VRAM` | none | the same for video memory. It holds the place itself, not `1` |
| `PS2X_WATCH_LOG` | `ps2x_watch.txt` | its file |
| `PS2X_WATCH_ON_F10` | off (any value) | starts with F10 |
| `PS2X_GSDUMP` | none | file name for captures; F9 writes one |
| `PS2X_GSDUMP_HISTORY` | 90 | pictures kept for `.flips` and `.pre` (2 - 600); `0` = none |
| `PS2X_GSDUMP_AT_FLIP` | none | capture at this picture; needs the history |
| `PS2X_AUTODUMP` | off (any value) | captures by itself when a picture has far fewer draws than the ones before |
| `PS2X_DUMPRAM`, `PS2X_DUMPTICK` | none, 1200 | memory to a file at this loop of the window; **only with `PS2X_SIFDIAG=1`** and a multiple of 120 |
| `PS2X_GSDUMPTICK` | none | capture in the same way, same limits |
| `PS2X_VU1_PROG_STATS` | off (`1`) | time per VU1 program |
| `PS2X_VU1_KEY_SAMPLE` | none | base name; F6 records VU1 runs |
| `PS2X_VU1_SAMPLE_DUMP`, `PS2X_VU1_SAMPLE_AT_SECONDS` | none | record at given seconds |
| `PS2X_VU1_AOT_VERIFY` | none | file; translated programs compared with the interpreter |
| `PS2X_VU1_AOT_VERIFY_KEY` | off (`1`) | F8 turns the comparison on and off |
| `PS2X_VU1_AOT_VERIFY_SELFTEST` | off | makes a wrong result on purpose |
| `PS2X_VU1_AOT_DUMP`, `PS2X_VU1_AOT_TRACE`, `PS2X_VU1_COLLAPSE_DUMP`, `PS2X_VU1_PAR_STUDY2` | off | recordings made for single studies |

## Tests and old replays

They were made for one question each. Look at the code before you use them.

| Switch | Meaning |
|---|---|
| `PS2X_MODEL_GUARD_TEST`, `PS2X_MODEL_GUARD_TEST2` | every n-th search gets an empty model |
| `PS2X_DRAW_GUARD_TEST` | from picture n on, a deleted object in a list |
| `PS2X_LOG_ASYNC_TEST`, `PS2X_LOG_ASYNC_SLOW_MS` | load and slowness for the log thread |
| `PS2X_TEST_WEAK_ENEMY`, `PS2X_TEST_DROP_REPLY` | only when compiled with `FADE_TEST` |
| `PS2X_SHC_BATTLE_STALL_CAPTURE`, `PS2X_SHC_BATTLE_EXIT_CAPTURE`, `PS2X_BATTLE_CALLBACK_CAPTURE` | path: writes memory when a battle hangs, ends, or at hit events |
| `PS2X_SHC_FUSION_REPLAY`, `PS2X_SHC_FUSION_REPLAY_BASELINE`, `PS2X_SHC_GARGOYLE_REPLAY` | start from such a file and test the recovery |

Names in older notes that are **not** in this program (they were in test builds only): `PS2X_GS_RECORD*` (still used by the recording build, `tools/dev/picture/recorder.py`), `PS2X_BENCH_UNCAP`, `PS2X_AB_*`, `PS2X_GS_PARTIAL_WAIT`, `PS2X_GS_BLOCKREAD`, `PS2X_VIF_LOOP`, `PS2X_IOP_PCHIST`, `PS2X_FNHOOK_AT`, `PS2X_WATCH32`,
`PS2X_VU1_PAR_STUDY`, `PS2X_VU1_MEMO_STUDY`, `PS2X_IOP_SPU2_READ`, `PS2X_GS_ROW_MOD`, `PS2X_SHC_BATTLE_ASSIST` (taken out before the release).
