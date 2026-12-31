# Speed

"Speed" here means `guest_vblank_per_s` in the log: 60 is full speed. Numbers are from a laptop with a Ryzen 7 5800H (8 cores, 16 threads, 8 GB of memory, AMD graphics in the processor) unless something else is said. All dates are in 2026.

## Where it stands (2026-12-31)

| Measured | Result |
|---|---|
| Random play on 12 saves of both discs, 200 s each (12-30) | 59.8 - 60.0 on average per save, never below 55.7, no errors, no audio underruns |
| First build made by `build.py`, no profile (12-31) | random play on 10 saves 59.9 - 60.0, never below 57.7; tour of 45 areas 60.0; five minutes of the final boss 59.4, lowest 46.8 |
| Tours through areas (12-30, busy PC) | disc 1 59.8 on average, disc 2 58.8 |
| Final boss, heaviest moves | falls to about 40 for some seconds |
| Memory | 380 to 450 MB, does not grow |
| Fewer cores (program tied to them, 12-31) | 8 cores: about 60. 6 cores: 58 - 59, lowest 43. 4 cores: 52 - 57 on average, lowest 22 - 45 |

## What limits the speed where

| Scene | Limit |
|---|---|
| Heavy boss moves (thunder, glow layers) | the drawing helpers: all cores busy. Large glow triangles with 4-bit textures are about a third of it (10.6 cycles per pixel), then glow triangles that add to the picture, small shaded triangles with 8-bit textures, and palette loads (over 800 per VBlank) |
| Heavy areas (ZI_00_U, QG_14_U, full towns) | the VU1 worker |
| Ordinary battles | the game thread |
| Walking about | nothing: the game thread waits 58 - 91% of the time |
| Small processors | the sum of all threads |

A picture is ready when the slowest thread is ready. Making another thread faster changes nothing in that scene, but it helps small processors and saves heat.

## What helped

| Date | Change | Gain when it was made |
|---|---|---|
| 12-03 | VU1 programs translated ahead of time | 3 - 4 times in replays |
| 12-04 | `sceGsSyncPath` does not wait for the worker | battles 16 - 19 -> 20 - 28 |
| 12-04 | first fast paths in the rasteriser | replay 6.0 -> 2.9 s |
| 12-05 | GIF packets on a thread of their own | fields +25% |
| 12-05 | second VU1 translator | 1.4 times |
| 12-06 | triangles 8 pixels at a time (AVX2) | title 25 -> 52 |
| 12-06 | GS thread does not wait for its helpers | large; the base for all later work |
| 12-08 | menu sprites, showing without waiting for a lock | menu 12 - 24 -> 57 - 60 pictures per second |
| 12-09, 12-11 | sound processor: faster loop 1.4 times, translated driver 2.6 times | game thread much less busy |
| 12-11 | uploads, copies and palettes in the helpers' ring | heavy room +38% |
| 12-12 | VU1 drawing programs on 3 threads | slow areas 30 - 43 -> 54 - 60 |
| 12-12 | blur sprites on several threads | one story scene 20 -> 60 |
| 12-14 | palettes taken from their upload | +5% in IN_00_U |
| 12-18 | 16-bit drawing 8 - 16 pixels at a time | glass shatter 40 -> 50 |
| 12-18 | glow layers, animated values by name | boss lightning +22% in slow stretches |
| 12-19 | transparent parts of glow layers left out | +11% there |
| 12-19 | hot game functions translated a second time | game thread -40% cycles in slow stretches |
| 12-19 | shown picture read by rows | 4.45 -> 0.96 ms per picture |
| 12-20 | main threads with higher priority | +4 to +11 in heavy areas on a busy PC |
| 12-20 | commands and pictures use memory again | GS front thread -17% |
| 12-20 | less bookkeeping | GS thread -12% |
| 12-22 | less memory | 519 -> 382 MB |
| 12-22 | new compiler profile | -4 to -6% cycles |
| 12-29 | wake fewer helpers, each picture shown once | -24% cycles |
| 12-29 | less work per thread, new profile | -12% cycles |
| 12-30 | full-screen effects by the drawing threads while drawing is late | +7.5% in slow stretches of the final boss |

Gains do not add up: many hit the same limit.

## What did not help

Try these again only with a new idea.

| Idea | Result |
|---|---|
| VU1: registers kept in local variables across a whole program | 0.96 times, that is slower. The best possible gain is 1.55 times |
| VU1: remember results of equal inputs | only 0.2% of the runs repeat |
| VU1: two threads for all programs | most programs use the state the one before left behind |
| VU1: 5 helpers instead of 3 | 30 instead of 44 in IN_00_U |
| Skipping the normalising of VU0/VU1 numbers | no gain within safe limits |
| Drawing: 4, 5, 6 or 12 helpers instead of 8 | slower on 8 cores |
| Drawing: strips of 4 rows or of uneven height | slower |
| Drawing: longer command queue or ring (256) | same or slower |
| Drawing: helpers spin instead of sleep, `MWAITX`, fixed cores, helpers with higher priority | same or slower, much more heat |
| Drawing: wait only for parts of a palette or of a barrier | no gain |
| Drawing: leave out groups of 8 transparent pixels in the thunder move | 8.8% slower |
| Drawing: read pixels ahead, padded counters, another fill loop | within the noise |
| Graphics chip in parallel for more kinds of draws | copies to the chip and back cost more than they save |
| Game may be 3 VBlanks ahead instead of 2 | no gain, more delay |
| Sound: fast path for reading the sound chip, mixing on another thread | no gain |
| Second, faster translation for more functions of the field | no gain; the field does not wait for the game thread |
| Drawing threads in place of the graphics chip all the time | slower outside of heavy scenes; now only while late |

**Uploads in heavy battles.** Textures with 8-bit data in the upper byte of a 24-bit picture (T8H) are loaded into the page that is being drawn to. The wait is real: skipping it gives a wrong picture. Only several versions of a
page in memory would help; that was not built.

## Ideas that are left

- Faster path for 4-bit glow triangles that add to the picture.
- Fewer palette loads in the thunder move.
- Copying long DMA chains with less work: about 2.3% of the game thread. Written as a sketch, never run.
- A profile (`--profile`) recorded for the current build.

## How to measure

`tools/dev/run/compare.py` follows these rules: use it.

The PC changes more than most improvements. These rules came from wrong results.

1. **Compare inside one run.** Best is a switch that the test build turns on and off every second, in the same scene, for some minutes. Compare neighbouring seconds.
2. **Or take turns.** Old, new, old, new, old, new: at least three rounds each. Never "all old runs, then all new runs".
3. **Count processor cycles per picture, not pictures per second.** At 60 every version looks the same.
4. **Look at the slow stretches,** not at the average. The average hides them.
5. **Write down the processor clock** ("% Processor Performance"). Heat or battery can hold it down for hours; 2 GHz instead of 4 was seen.
6. **Look what else runs.** A browser, a game launcher or Windows' memory compression took 1 to 10 cores. On 8 GB of memory, a compiler beside the game ruins the numbers.
7. **Standby.** A PC that slept in the middle gives a slow run. The Windows event log shows it.
8. **Battles differ.** Random encounters bring other enemies. Use the same save, the same inputs and the same area, or a recording.
9. **A minimised or hidden window** gives other numbers.
10. **A short capture does not predict a battle.** One change was faster in every replay and slower in the game. The reason was a waiting rule that stopped all drawing threads far too often; with the rule corrected the change was faster in the game too.
11. `uploads_per_s` counts new pictures. A scene made for 30 shows 30 at full speed.
12. For replay programs: `PS2X_GS_BAND_SHIFT=4` and at least 2 workers must be set **before the program starts**. With the default of the code, triangles were missing.
13. A replay must also end with the same video memory. Fast and wrong is easy.
14. Compiler profiles: a small change of code can shift the layout of everything by some percent. Compare two builds made in the same way.

Reading a profile: `PS2X_PROFILE=<file>` takes a sample each millisecond from the main threads. The offsets fit only to the `SHC.map` of the same link.

## Making a new compiler profile

The profile made with `--profile` is worth about 4 to 6% fewer cycles, and more after larger changes. The public build works without it. Measured on 2026-12-31 in four areas while standing still, public build without a profile against the last hand-linked build with one: 1.2% more cycles (+-1.4), both at 60. In heavy fights it was not compared well enough.

1. Build the counting version (`py tools/dev/testbuild.py game --name count --count`) and run it: opening film, loading, eight different areas, the menu, battles, both with fields and with recorded heavy scenes. It runs 2 to 10 times slower than normal, so press buttons by the
   game's own clock, not by seconds.
2. Save the counts often; a crash loses them.
3. Do not run two copies at the same time: they share their counters.
4. Merge, count the heavy scenes more than once, and link with `py build.py --profile <file>`. Tools: `tools/dev/profile`.
5. Look at the line of the linker that says how much of the profile was found. Below about 95% something is wrong; see [pitfalls.md](pitfalls.md).

This way was used many times with the old build scripts. With `build.py` and `tools/dev` it was not yet done from start to end when this was written (2026-12-31).
