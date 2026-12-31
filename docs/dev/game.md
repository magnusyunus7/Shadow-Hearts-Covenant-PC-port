# What is known about the game

All addresses are for the USA version: `SLUS_210.41` (disc 1) and `SLUS_210.44` (disc 2). The two program files, the
overlays and the IOP modules are the same on both discs. Addresses are given as `0x...`; `+0x..` is an offset in the structure
named before it. `gp` is always 0x4479F0. RAM addresses are the same as offsets in an F9 `.bin.ram` file.

Facts come from the disc files, a disassembly or the running game unless marked *unverified*. About 40 of the addresses here (script tables, field and
battle structures, the EE side of the sound) are not used by the code of the port; they were taken over from working notes and not checked again on 2026-12-31.

## Program file

| Range | Content |
|---|---|
| 0x200000 - 0x416F80 | code, entry 0x200008 |
| 0x416F80 - 0x437300 | data |
| 0x437300 - 0x437E80 | code of 34 static constructors, table at 0x437E80 |
| 0x437E80 - 0x43FC00 | data |
| 0x43FC00 - 0x45EA80 | bss |
| 0x429CE8 | a small patch for the console's kernel; left as data on purpose |
| 0x21708C - 0x2295xx | VU1 microcode: 49 uploads of 25 different images, 55 programs, uncompressed |

The file has one unnamed section. `tools/recomp/prepare_elf.py` gives it proper sections; without that the recompiler reads
data as code. The constructors 0x437450, 0x4376C0 and 0x437990 need entries of their own.

## Overlays

`OPENING.BIN` (id 3), `FIELD.BIN` (id 1) and `BATTLE.BIN` (id 2) are all loaded at 0x45EA80, one at a time. Format: Metrowerks "MWo3", a
0x40-byte header (magic, id, load address, sizes, constructors, name). The header is loaded too, so code starts at 0x45EAC0. Loader:
`mwOverlayInit` 0x3C58B0, called from 0x23A010.

Three different functions can have the same address, so each overlay is a bank of its own. The runtime reads the header in RAM to
choose the bank. The extra bank ZMAIN holds functions of the main program that only overlays or pointers call; it is always there and
asked last.

| Bank | Use |
|---|---|
| OPENING | title screen, intro |
| FIELD | walking about, scenes, menus, shops |
| BATTLE | battles |

## Disc and files

- `PKFINFO.TBL` lists the content of the `*.PKB` archives: 4,437 files and 42 folders. Names are in base 40 (decoder 0x22A360).
- The game looks files up with 0x215860 and then reads sectors by number, so the runtime must answer with the real sector numbers of the disc. That is why the
  disc images stay needed for playing.
- Different between the discs: `LSD.PKB` (2,306,114,928 bytes on disc 1, 2,835,891,584 on disc 2), `PKFINFO.TBL`, `SYSTEM.CNF` and the program file's name.
- File requests: queue 0x44A428, task with vtable 0x437F78, update 0x22AA10, queue of the EE loader 0x22B620. The IOP side is `FIO.IRX`.
- `FIO.IRX` starts a seek and only then stores "I am waiting". On the console the disc is slow enough. In the port the callback came first, the request was lost, and a
  battle started with no characters. Fix: `PS2X_IOP_CD_GATE` in `iop_emulator.cpp`.

### Disc change

- The disc is told by the volume set number in the disc's volume descriptor, read at 0x228880, not by `SYSTEM.CNF`.
- State word 0x43FC68 (gp-0x7D88): not 0 while the game asks for a disc. Wanted disc: gp-0x7D80.
- Start: 0x3EEA10 -> 0x228850. The prompt then waits at 0x22AA10 until the drive once reports an open tray (`sceCdStatus` = 1).
- The port changes images only while the state word is not 0, then reports the open tray once: `Kernel/Stubs/CD.cpp`, `imports/iop_cdvd.cpp`, `discswap_win.cpp`.
- A save made on disc 2 asks for disc 2 when it is loaded from disc 1. `PS2X_START_DISC=2` starts with disc 2 in the drive.

## Main loop, threads, clocks

| What | Where |
|---|---|
| Main loop | 0x409CC0 |
| Waits for the picture change | 0x40A21C and 0x40A2D0: spin until bit 4 at gp-0x7DC8 is cleared by the VBlank handler 0x2202F0. The runtime lets these loops pass quickly (`PS2X_SHC_IDLE_SKIP`, `_SKIP2`) |
| Thread 1 | the first thread; sleeps for good at 0x20A708. **Normal**, not a sign of a hang |
| Thread 2 | the game, entry 0x407E90 |
| Thread 3 | a helper |
| EE timer 0 | handler 0x4080E0 drives the task system; lists 0x43FE90 / 94 / 98 |
| Game clock | 0x43FCC8, about 983 ticks per second |
| EE timer 3 | must always run at the H-blank rate; the game reads it in 18 places and never starts it |
| Interrupts off / on | 0x213520 / 0x213568 |
| Wait for DMA and VU1 | 0x200D90 (`sceGsSyncPath`) |

- The game reads the revision of the GS chip at 0x409B10. Revision 7 or higher gives a clock of 983 ticks per second, else 4422. With revision 0 the Judgment Ring ran 4.5 times too
  fast. The runtime reports a retail revision (`PS2X_GS_CSR_REV`).
- A thread must not change in the middle of an interrupt handler: the timer handler wakes a thread first and removes its timer entry afterwards.
- The random number function 0x232CC8 must be the game's own translated code: numbers have 31 bits. A C++ replacement with 15 bits hung the first tutorial battle.

## Drawing

### Draw manager

Everything drawn hangs in 16 lists (layers) of the object at 0x45A200: heads at +0xC, 12 bytes each, counts at +0x40E0.

| Address | Function |
|---|---|
| 0x223670 | draws all layers |
| 0x223790 | calls each object's draw function: vtable at object +0x10, entry +0xC |
| 0x223900 | takes an object out of the lists |
| 0x223080 | base destructor |
| 0x3EFD20 | battle command ring: hides layers 0 - 10 while it is open (owner gp-0x7BF8, +0xA8; vtable 0x43BAD0) |

An object deleted while the ring hides its layer stays in the hidden list and is drawn later from freed memory: a freeze. Fix: `src/ps2xRuntime/src/shc/drawguard.cpp`.

### Models

| Address | Function |
|---|---|
| 0x2406B0 | find a part by name. Endless with an empty model: `src/ps2xRuntime/src/shc/nomodel.cpp` |
| 0x240840 | put an animation on every part. Same fault, same file |
| 0x240790 | third function of this kind; only called with a model |
| 0x240E80 | builds bone matrices |
| 0x24A530 | camera x bone matrix, with VU0 |
| 0x257318 | builds the upload of the object matrix; double buffer at object +0xB0 / +0xF0, parity byte 0x43FC30 |
| 0x25ED60, 0x261540 | set an animated value by name, compare names. Thousands of calls per picture in lightning moves; native in `src/ps2xRuntime/src/shc/animname.cpp` |

VU0 register `vf0` must be (0, 0, 0, 1) on every thread, else every matrix is 0 and nothing is drawn.

Character object: model pointer at +0x30. The event command 0x6AA at 0x34C320 asks for a part without testing for a model.

### VU1 programs

- All microcode is in the program file. `tools/vu1/vu1_table.py` has the places and hashes.
- The field program starts at 0x1E8. It marks vertices that need clipping and runs a second pass for them.
- Program jumps through a register go to 0x8D0 and 0x1100 only.
- Parameters of an object are in row 31 of the VU1 memory, its matrix in rows 19 - 22, the projection in rows 14 - 17.
- A field picture is one VIF1 chain of about 4,100 tags.
- A GIF packet can be split over two `DIRECT` commands.

### Pictures

- Two buffers at frame pointer 0 and 140 (24-bit colour, 640 x 448), or 512 x 448 at 0 and 112 in scenes.
- `sceGsSetDefDispEnv` 0x200508 must store display settings that are not 0, else the picture is off.
- Two functions read the screen back into memory: `sceGsExecStoreImage` 0x2011E8, and a copy of it at 0x35A7D0 (called from 0x359280) for Anastasia's album, which reads through VIF1. Both are done directly in
  `src/ps2xRuntime/src/shc/albumfix.cpp`.

### Effects

| Effect | Notes |
|---|---|
| Glass shatter at battle start | object pointer 0x43FDEC (gp-0x7C04), method 0x3E6710; state +0x1F4, frame counter +0x1F8, sub-state +0x1FC, its counter +0x200. The battle signals "ready" once through 0x3E7260. The port loads so fast that the signal came too early and was lost, and the effect ran on for ever. `src/ps2xRuntime/src/shc/shatter_signal.cpp` |
| the same, picture of the field | 0x3E9730: the picture chosen by the game is kept at the change to a battle (`tools/recomp/changes.py`, `Kernel/Stubs/GS.cpp`) |
| Memory it shares | block 0x2A00 of the video memory, 16 bits; the pause screen puts its 24-bit picture in the same place |
| Blessed light | 0x31E940 and 0x320730: empty entries in the packet; `tools/recomp/changes.py` |
| Judgment Ring | needle = 0.225 degrees x clock ticks; object vtable 0x4384E0, angle +0x18 |

### Videos

- Films: MPEG-2, 640 x 448, decoded by FFmpeg in `Kernel/Stubs/MPEG.cpp`.
- Small videos inside scenes ("ipum" files): player 0x245ED0, decoded in `src/ps2xRuntime/src/shc/scenevid.cpp`. Known in the Graveyard scene GY_05_U; one file in `FIELD.PKB`, two in `LSD.PKB` of disc 2.

## Battle

`battle` is the object of the battle, `actor` one fighter. The pointer to the 12 actors is at 0x440000, each 0x510 bytes.

| Place | Meaning |
|---|---|
| battle +0x28, +0x2A | phase and step |
| battle +0x2C | acting actor |
| battle +0x40C4 | slots, 24 bytes each |
| actor +0xB0, +0xB4 | flags |
| actor +0xB8, +0xB9 | state and sub-state |
| actor +0x12C, +0x130 | highest HP, HP |
| actor +0x134, +0x136 | MP |
| actor +0x138, +0x13A | SP |
| actor +0x14C | model |
| actor +0x160, +0x168 | position |
| actor +0x19C | command |
| actor +0x3C4, +0x3C6 | hits to do, hits done |
| actor +0x558 | list of effects (next +0x3C, owner +0x48, type +0x4C) |
| actor +0x514 | name of the animation (`idla` = standing) |
| 0x6C6730 | attack handler |
| 0x4C2D30 | hit callback |
| 0x6E47D0 | table of the phases |

**Attack stall.** Sometimes the last hit of an attack is never reported: hits done stay one below hits to do and the actor stands idle. The battle waits for ever. After 30 unchanged pictures in this
state the runtime gives the missing event (`PS2X_SHC_ATTACK_RECOVERY`; with an effect still attached `..._LIST`; for spells `..._SPELL`). Code: the first 900 lines of `ps2_runtime.cpp`. The root cause is not known
(*unverified*: a difference in timing between animation and hit events).

**End of a battle** waits for the sound manager (0x3679D8). If the reply to a music stop is lost, the screen stays white: `src/ps2xRuntime/src/shc/musicfade.cpp`.

`src/ps2xRuntime/src/lib/battle_assist.h` has small helpers to find the actors in memory. For a test that must not be lost, write HP with the live probe. For a whole fight (all moves of a boss) a small script outside the game that writes HP, MP and SP every few milliseconds works well: `tools/dev/debug/look.py` shows how to find the memory. The program itself has no such help on purpose.

## Field and events

| Place | Meaning |
|---|---|
| 0x74B1F0 | field object |
| +0x17C | fade |
| +0x1A8, +0x1B8 | regions, slots |
| +0x8F8 | region the player is in |
| +0x2130 | position of the player |
| 0x4F7FB0 | runs script commands; tables 0x610960 (below 0x20), 0x6108A0 (0x20 - 0x4F), 0x610860, 0x610820, 0x610790 |
| 0x7528A0 | state of the script machine |
| 0x506C90 | is a point in a region? |
| 0x511560 | moves a character (goes back at 0x5121B8) |
| 0x5052E0 | floor under a point |
| 0x505850 | point in a floor triangle |
| 0x4FC630, 0x4FC710, 0x3F8280 | change of the map |
| 0x4BA378 | search of a team in the menu; has no test for the end of the list |

- `PS2X_ZONE_LOG=1` logs regions and scripts.
- **Floor seams.** A point exactly on the line between two triangles belongs to neither. Yuri was sent back at the entrance of the Graveyard. The test at 0x505850 now has a tolerance of 0.00001 (`PS2X_GY_SEAM`,
  `tools/recomp/changes.py`).
- **Graveyard exit.** GY_00_D is left with "back to the previous map". That name is only stored when the player comes through the menu (0x3F4F20), not when a story script leads there; then the Graveyard
  loaded itself for ever. The runtime stores the name (`PS2X_GY_RETURN_FIX`, `ps2_runtime.cpp`).
- **Map names** look like `GY_05_U`: two letters for the area, a number, a letter for the variant. The automatic tours know 361 maps on disc 1 and 167 more on disc 2.
- Some maps show nothing or hang after a forced jump because the story state does not fit: OP_01_U has no picture, AP_02_U, SH_00_U and IN_00_DB turn elsewhere or stop. This is not a fault of the port as far as known.

## Sound

The EE part sends commands to the sound driver `SDRV_IOP.IRX` on the IOP; the driver writes to the sound chip through `LIBSD.IRX`.

| EE | |
|---|---|
| 0x43FD64 | pointer to the sound manager |
| 0x386680 | its update; +0x4E5 step, +0x4E6 waiting (1) or answered (2), +0x51C fade |
| 0x38CE70 -> 0x38CF40 | callback for replies |
| 0x3B5130 | sound script interpreter |
| 0x3B8270 | waits for an upload |

| IOP (driver at 0x80400) | |
|---|---|
| 0x8DE4C | handler of the 1 ms timer |
| 0x8DF48 | handler of the note timer |
| 0x8BE20 | plans the next note |
| 0x81CDC | sequencer |
| 0x82E4C, 0x82F14, 0x8CAC4 | loops over 128 channels, mostly unused ones. The runtime skips these (`PS2X_IOP_SCAN_SKIP`, `PS2X_IOP_SCAN3`) |
| 0x81880 | loop over voices (`PS2X_IOP_VOICE_SKIP`) |
| 0x902C8 | flag byte, changed with interrupts off at 0x8BEA8 - 0x8BEC8 |

- The driver's handlers read the timer's counter and expect that it already started again from 0 at the match, before the handler runs. With the reset after the handler, music played too fast
  (`imports/iop_timrman.cpp`, `PS2X_IOP_TIMER_ZR`). A handler that did not finish in its time must keep the timer alive (`PS2X_IOP_TIMER_KEEP`), and a match that is
  already past when the handler returns must still fire, else notes never end.
- It also expects that no interrupt comes while it has them off. Otherwise, rarely, a reply was lost at a change of music and the game froze (`PS2X_IOP_IRQ_GATE`).
- A long handler must be allowed to finish: `PS2X_IOP_TIMER_BUDGET`.

## Saves

- A memory card is a folder; a save is a folder `BASLUS-21041-SH2...` in `mc0` or `mc1`.
- The main file has 12,332 bytes. The first word is the sum of all other bytes from offset 4 on, as an unsigned 32-bit number.

| Offset in the save | Meaning |
|---|---|
| 0x220C | name of the map, 16 bytes |
| 0x2244 | position, 8 bytes; zero = the map's own start |
| 0x2CB0 | teams, 32 bytes each: name 15 bytes, +0xF number of members, +0x11 active, +0x12 ids |

- In RAM the save block lies so that the map name is at 0x10230C. RAM address = save offset + 0x100100.
- To see a story scene again: copy the flag bytes that differ from an F9 RAM file of that moment into a **copy** of a save and correct the sum. The scene in GY_05_U needed the bytes at 0x22E2, 0x22E8, 0x27CA and 0x2BE0.
- While saving the game calls `icon.sys` `xxxx.xxx`. If the program ends in that moment, the save disappears from the list. The runtime puts the name back at the next start (`PS2X_CARD_SAFE`).

## Library functions with special needs

- `printf` family: the game passes argument lists with slots of 8 bytes (`Kernel/Stubs/LibC.cpp`). Wrong numbers in menus came from this.
- `sceSifSendCmd` gets arguments 5 and 6 in `t0` and `t1`.
- `FIO.IRX` needs `SetAlarm` / `iSetAlarm` and `sceSifSetDmaIntr`.
- 0x215860 (`sceCdLayerSearchFile`) is mapped to the normal search in `src/ps2xRuntime/src/lib/game_overrides/shadow_hearts_covenant_usa.inl`.

## Which fix is where

| Fault | Fix | Off |
|---|---|---|
| Pause picture is garbage after a battle | `src/ps2xRuntime/src/shc/shatter_signal.cpp` | `PS2X_SHC_SHATTER_SIGNAL=0` |
| Freeze: deleted object drawn | `src/ps2xRuntime/src/shc/drawguard.cpp` | `PS2X_DRAW_GUARD=0` |
| Freeze: part of an empty model | `src/ps2xRuntime/src/shc/nomodel.cpp` | `PS2X_MODEL_GUARD=0` |
| White screen after a battle | `src/ps2xRuntime/src/shc/musicfade.cpp` | `PS2X_MUSIC_STOP_TIMEOUT=0` |
| Album photo and screen copies garbled | `src/ps2xRuntime/src/shc/albumfix.cpp` | `PS2X_STORE_READBACK=0`, `PS2X_STORE_DIRECT=0` |
| Moving picture in a scene garbled | `src/ps2xRuntime/src/shc/scenevid.cpp` | `PS2X_SCENE_VIDEO=0` |
| Lightning moves slow | `src/ps2xRuntime/src/shc/animname.cpp` | `PS2X_ANIM_NATIVE=0` |
| Battles slow: needless wait | `src/ps2xRuntime/src/shc/syncpath_nowait.cpp` | `PS2X_SHC_SYNCPATH_NOWAIT=0` |
| Attack never ends | `ps2_runtime.cpp` | `PS2X_SHC_ATTACK_RECOVERY=0` |
| Graveyard cannot be left | `ps2_runtime.cpp` | `PS2X_GY_RETURN_FIX=0` |
| Yuri sent back at the Graveyard | `tools/recomp/changes.py` | `PS2X_GY_SEAM=0` |
| Blessed light wrong | `tools/recomp/changes.py` | none |
| Battle without characters | `iop_emulator.cpp` | `PS2X_IOP_CD_GATE=0` |
| Freeze at a change of music | `iop_emulator.cpp` | `PS2X_IOP_IRQ_GATE=0` |
| Music too fast, endless notes | `imports/iop_timrman.cpp` | `PS2X_IOP_TIMER_ZR=0`, `PS2X_IOP_TIMER_KEEP=0` |
| Judgment Ring too fast | `ps2_memory.cpp` | `PS2X_GS_CSR_REV=0` |
| Diagonal walking instead of running | `ps2_pad.cpp` | `PS2X_PAD_SQUARE=0` |

## Not a fault

- Joachim can be invisible: that is one of his forms.
- The Judgment Ring can be tilted.
- The sound is 0.18 to 0.25 seconds behind the picture; that is the size of the sound buffer.
