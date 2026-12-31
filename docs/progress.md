# Progress log

## Milestone 1: first picture (2026-11-23)

Boot reaches the disclaimer screen and the title logo. Fixes, in the order they were needed:

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 1 | ~3,000 analyzer errors | data decoded as code | `main2elf.py` re-sectioning |
| 2 | pink screen, stuck at `0x437300` | static constructors never run | `.text.init` section + `addctors.py` |
| 3 | stuck at `0x3B9000` | EE→IOP SIF commands not delivered; handler `gp` = 0 | SIF command path in runtime + IOP |
| 4 | IOPUTY lookup returned -1 | guest command table not written through | write-through in IOP RPC |
| 5 | "no configured CD image" | — | `PS2X_CD_IMAGE` |
| 6 | endless RPC bind | `sceCdLayerSearchFile` | game override |
| 7 | hang at `0x3ED5B0` | t0/t1 args, IOP alarms, real LSNs, `sceSifSetDmaIntr` | runtime + IOP |
| 8 | hang at `0x3B66F8` | Timer 3 not running | free-running Timer 3 |
| 9 | hang at `0x23ABB4` | thread switch inside the Timer 0 handler | defer preemption until handler returns |
| 10 | jump to `0x45EB60` | overlays not recompiled | overlay banks |
| 11 | jump to `0x2179B0` | main functions called only from overlays | `ZMAIN` bank |
| 12 | movie thread waits forever | `sceMpegCbNodata` never called; DMA ch4 ignored | IPU-ring feed to FFmpeg |
| 13 | livelock in Timer 0 handler | time-slice yield inside interrupt context | no yield while in a handler |
| 14 | — | interrupts delivered during `di` | gate interrupt delivery on Status.EIE |
| 15 | pink screen with rendering running | PMODE = 0 | correct `sceGsSetDefDispEnv` |

## Verified on Windows (run9, 2026-11-23)

* MSVC Debug build with the runtime patch and the ZMAIN bank boots on the playtester's machine and shows an image in place of the pink screen.
* PMODE=0x66 and SMODE2=1 are set. The game draws into two alternating buffers (FBP 0 and 140), and both memory-card ports return "no save directory" (-4) as expected for a fresh card.
* The frame rate is very low: about 2 `[frame:upload]` lines per 120 runtime ticks. The Debug build (`/Od`, runtime checks) is the main suspect. This has not been measured yet.

## Milestone 2: full speed into the first 3D scene (2026-11-24)

Release build on the playtester's machine: New Game, skip the movie, and the first in-engine 3D
room renders. Fixes, in the order they were needed:

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 16 | jump to `0x3DA1B0` after the movie skip | 12 more main functions reached only from overlays | added to the `ZMAIN` bank |
| 17 | Release build: `C1002` out of heap, then `C4653` | multi-MB generated functions in unity batches; PCH built with `/O2` | files over 1 MB build alone, `/Od /Ob0`, no PCH (`CMakeLists.txt`) |
| 18 | after New Game the game ran ~13x slower than on Linux | per-function trace log flushed two lines to disk on **every** recompiled call (97% of game-thread time, 3.3 GB log) | trace is opt-in: `PS2X_FNTRACE=1` |
| 19 | white screen after skipping the movie | function at `0x24C930` sits right after another one's `jr ra` + padding; the analyzer merged it, so it had no entry | entry added; a scan of the whole executable found **175** such spots, all added (`config/main_overlay_entries.toml`) |
| 20 | 3D scene black, game otherwise running | VU0 `vf0` was zero on every thread the game creates (`StartThread` reset the context to all zeros). Game code builds identity matrices from `vf0` with `VMR32`, so all bone matrices, and with them every model matrix, came out zero | `vf0` = (0, 0, 0, 1) for new threads (`EeScheduler.cpp`) |

How fix 20 was found (each step verified):

1. GS snapshot: both framebuffers fully black; only degenerate sprites drawn.
2. GIF capture: every VU1-generated vertex had XYZ = 0 and the ADC (no-draw) bit set; colours and
   texture coordinates were normal.
3. VU1 data memory: the object matrix (rows 19–22) was all zero; the projection rows were fine.
4. The EE uploads that matrix (`UNPACK V4-32`, 4 qwords, row 19) from a double-buffered slot in the
   model object; both copies were zero.
5. Host watchpoint on the object: `0x24A530` writes it every frame as camera × bone matrix; the
   camera matrix was fine, the bone matrices zero.
6. Watchpoint on a bone entry: `0x240E80` writes zeros; it starts from an identity matrix built
   from `vf0`, which was zero on that thread.

Also verified:

* Speed: Release build about 15–20 fps on the playtester's machine (Debug was ~1 fps).
* The black screen after New Game is a movie; START pauses it and **triangle** (V key) skips it.
* Rejected hypothesis: Windows timer granularity. Timed scheduler waits were not the bottleneck
  (the trace log was); the experiment was removed.

## Milestone 3: title menu and the first story cutscene (2026-11-25)

The title screen and its menu draw correctly, New Game reaches the first story cutscene, and its
room renders completely and stays on screen. Fixes, in the order they were found:

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 21 | movie pixels written over the second display buffer | `sceMpegGetPicture` wrote a whole frame regardless of the buffer size the game passed | write at most `mbCount` × 1024 bytes (`MPEG.cpp`) |
| 22 | jumps into the heap (`0x75F418`, `0x989730`) | a recursive function paused at its own self-call by a scheduler checkpoint was treated as finished, so the caller skipped ahead | only treat the call as finished if no checkpoint fired inside it (`ps2_runtime.cpp`) |
| 23 | 3D black again in some scenes | `vf0` was only fixed for new threads; interrupt handlers and other invocations still saw zero | `vf0` = (0, 0, 0, 1) before every dispatch (`EeScheduler.cpp`) |
| 24 | VU1 matrices overwritten | an `UNPACK` split across two DMA transfers was dropped and the rest of its data parsed as VIF codes | carry an incomplete VIF command into the next transfer (`ps2_vif1_interpreter.cpp`) |
| 25 | title menu missing, speckled textures | a GIF IMAGE transfer continued in the next `DIRECT` was resynchronised from raw VIF words | continue the image inside the next `DIRECT` payload |
| 26 | cutscene room blinking on and off; her hands missing | the DMA chain walker stopped after **4096 tags**; this room sends about 4100 per frame, so the tail (room objects and the final `STCYCL 1/1`) was dropped, which also scrambled the next frame's matrices | no practical limit (2^20, only a loop guard) (`ps2_memory.cpp`) |
| 27 | black diagonal over half the screen; broken subtitles | the game splits a GIF tag and its data across two `DIRECT` commands; the GS parser started afresh on each, so the fade sprite turned into a giant triangle | hold an unfinished PATH2 tag and join it with the next `DIRECT` |
| 28 | flicker on the black screen before the MIDWAY logo | upstream presenter showed the back buffer whenever the displayed one was all black | heuristic off by default (`PS2X_BLACK_FALLBACK=1` restores it) |

How fix 26 was found (each step from logs or snapshots):

1. Per-frame triangle counts: about 1,320 (character only) most of the time, about 2,200 for
   bursts of 10 frames every ~2 s.
2. Same VU1 program, same number of calls, same per-object parameter blocks, nearly the same VIF1
   byte count on good and bad frames: the game sent the room every frame.
3. A check for unexpected writes to the matrix rows found `UNPACK`s running with `CYCLE = 0103`
   (skipping write) where the game had set `0101`: the command resetting it had never arrived.
4. The per-frame DMA log stopped at exactly 4,101 segments: the 4,096-tag cap.

Also changed: the presenter reads the display registers and copies VRAM under the same lock, so a
flip cannot land between the two (`PS2X_PRESENT_LOCKED=0` for the old behaviour).

Rejected hypotheses (tested and reverted): the game drawing into the displayed buffer (swaps were
always correct), per-thread VU0 registers (sharing them changed nothing), the 65,536-cycle VU1
budget (never reached).

## Milestone 4: character animation in the first room (2026-11-27)

The Windows Release playtest reached the end of the room cutscene and continued after
skipping the following scene. The playtester reported better character models and
movement and did not notice the previous character flicker. Hair motion still looks wrong.

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 29 | Characters collapse or flicker in the first room | The packed animation decoder uses EE `PREVH`. The recompiler reversed all eight halfwords, which let stale upper-register data replace the packed footer. | Reverse the four halfwords in each 64-bit half independently in `mmi_translation_helpers.cpp`. |

A saved RAM capture showed a local bone translation near `(-24.64, -128.04, -228.38)` in a
bad sample. After the fix the watched samples stayed near the expected pose, around
`(-0.9, -3.8, -6.4)`, apart from explicit identity writes. The Release runner and
recompiler built successfully. A fresh recompile emitted the corrected instruction,
and an offline check passed 1,000 lane patterns plus a packed animation sample.

Before the animation fix, performance profiles measured about 5 frame uploads per second
in the heaviest room stretch and about 13 in lighter sections. VU1 dominated the slow
stretches. The source patch includes the VU1 scheduling and arithmetic optimizations used
in those runs.

## Milestone 5: story movies around the first room (2026-11-27)

Windows Release playback now works for the previously black movie before the room
and the “1915” movie afterward. The playtester continued beyond both scenes. The run
log recorded decoded 512×448 frames from both movie handles.

| # | Symptom | Cause | Fix |
|---|---|---|---|
| 30 | Black movie before the first room and a stalled “1915” subtitle after it | `sceMpegCreate` left three status words in reused MPEG work RAM. A nonzero word at offset zero made guest `sceMpegIsEnd` report end-of-stream before the first picture. | Clear the guest status words when creating a movie. |

The Release build passed a regression check using the stale work-buffer values from
the capture. The issue and the fix were verified on the same Windows setup.

## Milestone 6: faster VU1 execution in a busy cutscene (2026-11-27)

As the camera tilted from the sky into the scenery, the matching busy stretch drew
about 8,500 primitives and ran about 1,130 VU1 programs per display flip. VU1
accounted for about 72% of game-thread samples during the slowdown.

The interpreter now reuses cached instruction pairs directly and selects the
retirement schedule once per program run. The same 96 captured VU1 programs
produced identical GIF packets and final state in replay. The median replay
time fell from 1.20 s to 1.09 s across eight paired measurements. All 40 VU1 tests
passed with the retirement optimization enabled and disabled.

In one matched Windows Release comparison, the median display upload rate rose
from 4.59 to 5.28 per second. The cutscene played through and the most demanding
section remains slow.

## Milestone 7: correct hair rotation in the first room (2026-11-27)

The hair pose routine computed its normalization input in $f3. The recompiler
translated the EE SQRT.S instruction using fs, so that instruction took the
root of $f0, which still held 1.0. SQRT.S reads ft on the EE. The translator
and the four affected runner files were corrected.

An offline replay rebuilt the pose from each of three captures. The old code
stretched a hair bone axis to 2.40 times its unit length in the worst capture.
After the fix, the tested axes were within 0.02% of unit length in all three
captures. All eight floating-point tests passed, and the Windows Release
playtester confirmed that the hair looks right in the room cutscene.

## Milestone 8 — walk around Apoina Tower and finish the first battle (2026-11-29)

The Windows playtest reached playable Apoina Tower, cleared the Battle Basics
stall after the first Judgment Ring attack, and returned to field gameplay
after the first battle.

| Symptom | Cause | Fix |
|---|---|---|
| Stalled transition after the camera pan | An indirect call targeted an unregistered FIELD entry at `0x520da0`. | Register the entry in the FIELD overlay configuration. |
| Faint “Skip Movie” overlay during gameplay | A Z comparison rejected the framebuffer refresh even though the game had disabled the depth test. | Gate the comparison and depth writes on GS TEST.ZTE. |
| Character animates in place | Rounding CVT.W.S to nearest selected the wrong collision grid cell. The validator then restored the previous position. | Truncate toward zero and saturate out-of-range inputs to the signed 32-bit limits. |
| Host crash entering battle | A recompiled battle routine needed nearly 1 MiB of stack on its own. | Reserve 32 MiB for Windows runner threads through the linker. |
| Battle load stuck on the transition image | The loader called the unregistered BATTLE entry at `0x5cf5c0`. | Register the entry and the adjacent jump routines in the BATTLE overlay configuration. |
| Battle Basics stays on “Demonstration” after the first attack | The host RNG stub produced 15-bit draws for code that scales a 31-bit value. Nicolai could not find a valid position to continue the tutorial. | Recompile the original guest RNG at `0x232cc8` and register its resume address. |

A GIF replay verified the framebuffer refresh, and all 74 GS tests passed.
The collision validator accepted 25 saved test cases across five captures
after the conversion fix, and all nine floating-point tests passed.
An offline dispatch check verified the argument adjustment and return path
for the eight added BATTLE entries.

The guest RNG matched all 64 reference draws. With the stalled battle state
loaded, the old stub produced no valid positions across seven updates.
The restored guest routine found five positions on the first update.
The playtest then passed the stall and reached the FIELD overlay again.

## Milestone 9 — save and reload in Apoina Tower (2026-11-29)

The Windows playtester confirmed that saving at the first Apoina Tower save point
and loading the resulting slot both worked. The runtime wrote the save slot and
its supporting memory-card files to the emulated card.

## Milestone 10 — faster VU1 and battle fixes in the experimental build (2026-12-03)

This work runs in a separate experimental Windows build. It is not yet part of
the port patch in this repository.

| Area | Finding | Change |
|---|---|---|
| VU1 speed | Interpreting each VU1 microprogram limited busy scenes. | Translate the game's 15 captured VU1 programs to C++ ahead of time and run VU1 on its own thread. Untranslated programs fall back to the interpreter. |
| Yuri soft-lock | After three ring hits on a surviving enemy, the attack handler at `0x6c6730` waited for a third hit event that never arrived. Recovery for this stall existed only for Fusion. | Apply the same recovery to every battle command. |
| Judgment Ring speed | The runtime reported GS revision 0 in `GS_CSR`. The game then programmed EE Timer 0 at about 4,422 Hz instead of about 983 Hz, so its game clock and the ring needle ran 4.5 times too fast. | Report GS ID `0x55` and revision `0x1B`, as retail hardware does. |

The translated programs matched the interpreter bit for bit on four VU1 replay
captures, and a randomized comparison found no differences. Replays ran 4.1 to
4.35 times faster than the earlier VU1 shortcut build. Field roaming rose from
3–12 to 16–21 frames per second.

The playtester confirmed that Yuri's three-hit attack no longer locks the battle.
In an offline run, the game clock advanced 16.4 ticks per vblank with the GS
revision fix, down from 73.7. The ring speed still needs an in-game check.

Battles still run below full speed, typically 10–40 vblanks per second. A
profile of a heavy battle stretch showed the VU1 thread blocked about a quarter
of the time on a full GS queue, so the GS pipeline is the next bottleneck.

## Milestone 11 — Judgment Ring at original speed (2026-12-03)

With only the GS revision fix, the field played in slow motion. The game uses its
1 kHz clock to keep motion at the right speed when frames drop. That clock counted
emulated time, and the emulator reached only 15–40 of 60 vblanks per second.

Timer 0 still advances only with emulated cycles, so its interrupts stay tied to
emulated execution. Each cycle now counts k times, where k is the ratio of host
time to emulated time over the last 100 ms, limited to 1–6. At full speed k is 1.
Firing Timer 0 interrupts directly on host time was rejected: a new interrupt was
always due when the previous handler returned, and the main thread never ran.

In an offline run, the clock advanced 916 ticks per real second against a target
of 983 while RAM captures slowed the frames. The playtester confirmed that the
ring now spins at its original speed and that field motion is normal.

The GS revision and Timer 0 changes are now in the port patch. The `live/` folder
records the sources of the other hand-built objects in the playable build, along
with the scripts that patch the generated game code. It does not include
recompiled game code or translated VU1 programs.

## Milestone 12 — no garbage frame after skipping a post-battle cutscene (2026-12-04)

Skipping the cutscene after a battle flashed one frame of green and purple pixels. The
flash was too short to catch with the two-flip F9 history, so F9 now keeps the VRAM and
display registers of the last 90 flips; a small viewer turns them into images and scores
each one. The bad frame was the pause screen drawing its saved 24-bit screen grab from GS
block `0x2A00` after a 16-bit screenshot had been uploaded over it.

That screenshot belonged to the glass-shatter effect from the start of the battle. The
effect waits for a one-time "battle loaded" signal that expires after 9 frames. On a PS2
the disc load takes long enough that the effect is already waiting; in the port the load
is instant and the signal was lost. Every battle RAM capture taken so far showed the effect
stuck in that state, still uploading its screenshot and drawing invisible shards every
frame. The fix keeps the signal until the effect is ready. The playtester confirmed the
flash is gone. A rare battle hang seen once during this test did not happen again with
the fix on or off.

Also tried: a GS frontend that hands draws to its helper threads without waiting. It was
15–20% faster on offline battle replays but made no difference in game, because battles
wait on VU1 and its worker syncs rather than on the GS. It is not part of the build.

Play-testing has reached about 5 hours into the game, well past Apoina Tower and the
world-map transition into Domremy.

## Milestone 13 — faster battles (2026-12-04)

In battles the game thread spent 35-60% of its time waiting for the VU1 worker, inside the
game's once-per-frame `sceGsSyncPath` call, although the answer it was waiting for never
changes in the port. That call no longer waits. The same battle went from 16-19 to 20-28 of
60 frames per second, and the pause before the victory screen, which is timed in frames, is
short again. The VU1 worker is now the limit (70-100% busy).

The 15 translated VU1 programs were checked in the same battle with the F8 self-check: about
1.2 million runs, all identical to the interpreter.

## Milestone 14 — faster GS rasteriser and smooth battle audio (2026-12-04)

With the VU1 waits gone, the GS thread became the limit in battles. The CPU rasteriser now
has fast paths for the common cases: triangles, sprites, texture uploads and palette loads in
the 32-bit, 24-bit and 8/4-bit palette formats compute VRAM addresses directly instead of going
through the generic per-pixel functions, and the parallel draw threads read textures straight
from VRAM. The 128x128 sprite passes that draw onto their own texture, which had to run on one
thread, are split across the draw threads. A recorded battle frame sequence replays in about
2.7 s instead of 6.0 s, and every saved capture produces the same VRAM, bit for bit, as the old
rasteriser. In game the save menu is clearly smoother and battles a little smoother.

Battle sound came out in short bursts because the emulated sound chip makes sound at the
game's speed, about a third of real time in battles, while the PC plays it in real time. The
sound is now stretched to fill real time at the same pitch, so it plays without gaps; it only
sounds slower while the game is slow. When the game keeps up, the sound passes through
unchanged, about 0.15 s later than before. The playtester found battles sound much better.

Also tried: sending GPU sprite draws without waiting for them. The output was the same and the
GS thread waited less, but the total time did not change (the integrated GPU shares memory and
power with the CPU), so it is not part of the build. One freeze at the start of a battle was
seen once in this test (all game threads waiting, sound still running) and did not happen again.

## Milestone 15 — played to the end (2026-12-18)

The game was played by hand from the first scene to the ending on both discs, with a test aid that
refills HP, MP and SP in battles switched on; the released program does not have it. Freezes met on the way were traced and fixed: at
the entrance of the Graveyard, in a town, at music changes, after the final boss and when an area looked for a model that was not
loaded. Since then the game also plays by itself: random input from many saves, and a tour of all 361 areas of disc 1 and 167 of
disc 2.

Between milestones 14 and 15 most of the work went into speed. Fights that ran at 16 to 28 of 60 now mostly run at 55 to 60. What helped
and what did not is in [dev/performance.md](dev/performance.md); every single step is in [../live/README.md](../live/README.md).

## Milestone 16 — first release, buildable from your own discs (2026-12-31)

One command, `build.py`, now makes the whole program from two disc images: it translates the game code, 55 programs of the
vector unit and the sound driver, compiles about 1,100 files and packs the finished folder. Before, the program was linked by hand from
parts of many experiments. The complete hand-written source is in `src/`, the test and measuring tools are in `tools/dev/`, and what is known
about the game and the port is in [dev/](dev/README.md).

New for players: a launcher that finds the disc images, sets the options and makes a report file; picture in 4:3, full screen with F11;
notices of all used software. Two faults were fixed: a frozen picture with music going on when an object was deleted at the wrong
moment of a battle, and a missing entry for figures that carry a light.

Tests of the build made by that command (2026-12-31, Ryzen 7 5800H): random play on ten saves of both discs, 200 s each, 59.9 to 60.0
VBlanks per second on average per save, never below 57.7; five and a half minutes of the final boss, Fearsome Thunder and Final Revelation among its moves, 59.4 on average, 46.8 at the lowest; a
tour of 45 areas of both discs, all reached, 60.0 on average. No errors and no gaps in the sound. A second clone made the same 7,473 translated files, byte for byte.

One old fault went away with it: 31 of the largest game functions, mostly for battles, had been compiled on 27 November and never again. They still
rounded numbers where the console cuts them off. All builds linked by hand had this.

## Known limits

* The heaviest boss moves drop to about 40 of 60 for some seconds, also on a fast processor. Four cores are not enough for every fight.
* Only the USA version works.
* Tested on one PC with an AMD processor and graphics chip, and by one tester on another PC.
* Side quests and shops have been played less than the main story.
