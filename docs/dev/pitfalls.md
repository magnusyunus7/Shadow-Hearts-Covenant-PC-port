# Pitfalls

Mistakes that cost hours or days, and how to notice them.

## Missing entry points

The most common cause of a freeze that nobody saw before.

PS2Recomp finds functions by following calls. A function that is reached only through a pointer, a table or from another program file is glued to the function before it. When the game calls it, there is
no function at that address.

| | |
|---|---|
| How it looks | black or frozen picture, sound goes on; the game thread is gone |
| In the log | `[guest-branch:missing-target] ... source=... target=...` |
| Not the cause | the main thread at 0x20A708: it always sleeps there |

Kinds that were found:

- a small function after the end (`jr ra` and padding) of another one;
- tiny jump functions (`j` elsewhere with one `addiu a0` in the delay slot), which C++ classes with several base classes use: 58 of them in FIELD alone;
- functions that stand only in a table of virtual functions;
- functions of the main program that only an overlay calls;
- places inside a function where it goes on after a call.

What to do:

1. Is the target in the main program (below 0x45EA80) or in an overlay? Which overlay was loaded?
2. Check that the address is the start of a function or a place after a call. An address in the middle of data means that something else broke before: a wild pointer.
3. Add it to `config/main_entries.toml`, `FIELD.toml`, `BATTLE.toml` or `OPENING.toml`.
4. `py build.py`. `tools/recomp/entrycheck.py` stops the build when a table address has no entry in its function.
5. Look for others of the same kind. One missing jump function meant 57 more.

## The function table

- The table has a slot for **every address at which a function can be entered**, not only for its start: the places after calls are in it too. To replace a function by hand with an own one that can be
  resumed, all its slots have to change. `replaceFunction` changes the start.
- Translated functions call each other **directly** where the target is known. Such calls do not go through the table: a replaced function is not used by them, and neither the live probe nor
  a hook sees them. Check who calls the function first. If callers are direct, change the function itself with `tools/recomp/changes.py`.
- Overlays share addresses. A replacement for an address above 0x45EA80 must first look which overlay is loaded (magic 0x336F574D at 0x45EA80 and the id after it).
- `ctx->pc` must be right when a replacement returns: set it to `ra`, as the short files in `src/ps2xRuntime/src/shc` do.
- A replacement that calls the old function has to stand a thread change in the middle of it.

## Faults of the recompiler

Corrected by `patches/ps2recomp-e563698.patch`, the last one in `ps2_runtime_macros.h` (`ps2_fpu_cvt_w_s`). If PS2Recomp is updated, test these first:

| Instruction | Fault | How it looked |
|---|---|---|
| `sqrt.s` | took the wrong source register (`fs`, must be `ft`) | hair turned wrongly |
| `prevh` | must reverse each 64-bit half by itself | figures collapse or flicker |
| `vclipw` | must compare with the absolute value of w, flags in the order +x -x +y -y +z -z | things clipped wrongly |
| `cvt.w.s` | must cut off, not round, and stop at the 32-bit limits | figures walk on the spot: the wrong cell of the floor grid was looked up |

More points:

- `vf0` must be (0, 0, 0, 1) in every thread's context.
- Data in the code section is read as code. `prepare_elf.py` separates them; do not feed the original file to the recompiler.
- A new version of PS2Recomp writes other text. The hashes in `changes.py` then stop the build. That is on purpose: look at every place again.
- `hotgen.py` refuses a function with a statement it does not know. Do not widen the list without knowing what the statement can see of the context.

## Compiler and linker

- **Very large functions.** Some units need more than 3 GB with `inline.h` and end with error C1002 or stop the PC. They are listed in `config/large_units.txt`.
- Never force the compiler to inline the large `switch` of an interpreter: compile time explodes.
- **Same inline function in many objects.** The linker takes the first copy. `special_fast.cpp` must stay the first object, or the slow copy wins without any message. `/FORCE:MULTIPLE` is on, so `build.py` looks at the messages itself: only the
  known pairs (`CloseWindow`, `ShowCursor`) may be there twice.
- `iop_spu2.h` is used by two source files. If only one is compiled again after a change, half of the program works with the old structure. `build.py` watches headers; a compile by hand does not.
- **Old objects keep old headers.** Until 2026-12-31 the program was linked by hand, and 31 very large game functions (mostly battles) still came from the day before `cvt.w.s` was corrected: they rounded where the console cuts off. Nobody noticed for a month. `build.py` keeps a hash of every source and header for each object; do not go around it.
- **Static variables inside hot functions** cost a check at each call. Read settings once into a global. The order of initialising globals between files is not fixed: do not read one global from the start value of another file's global.
- A large `thread_local` object that a template touches costs a call each time.
- 32 MB of stack are needed (`/STACK`).

### Compiler profile

- The linker finds the part of an object in the profile by the **output path of the object** (`/Fo`) and a name mark for anonymous namespaces. Another folder or a renamed file loses the profile, without an error.
- The only sign is the line with the percentage of the profile that was found. 99.8% is right; it once was 64% for weeks.
- Always link from a **copy** of the `.pgd`: the linker writes into it.
- Copies of the instrumented program that run at the same time mix their counts.
- An address from a profile or a crash belongs to the `.map` of the same link and to no other.

## Threads and order of drawing

- **A missing wait shows rarely.** One wrong picture in some hundred, only on a busy PC. Tests must run in several copies with other programs beside them.
- Which pages does a draw really touch? Forgotten ones were: columns past the width of the buffer (they lie in the memory of the rows below), the palette, the depth buffer when only the test is on, textures that wrap around.
- One pixel more "to be safe" is not free: it stopped all drawing threads two to three times as often.
- Texture memory is only read again after a TEXFLUSH. The game always sends it. Random test lists without it show differences that are not faults. Random lists must also keep x below the width of the buffer, or they test another rule than intended.
- Whoever waits must not hold the lock that the others need. The menu was stuck at 12 pictures per second because of that.
- An object handed to another thread must be copied, not pointed to: the game writes the same memory again at once.

## Timers and sound

- The sound driver is a program with interrupts. Three things have to be as on the console: the counter starts again before the handler runs; a handler must be able to finish; no interrupt while the driver has them off.
  Each fault gave a different report: music at double speed, notes that never end, a freeze at a change of music about once in hours.
- "Music too fast" is not a question of the sound output. Look at the `[iop-timer]` lines first.
- The port is **faster** than a console at reading the disc. Several faults come from answers that arrive too early: battle without characters, the glass shatter. When something hangs right after loading, think of that first.
- Do not feed emulated timers from the clock of the PC inside interrupt handlers. It was tried for timer 0 and broke the task system.
- After a slow scene the game must not run faster to catch up. It looks like fast forward.
- Interrupts of the EE: never change the thread in the middle of a handler.

## Fixes that hide faults

- The recovery for attacks, music stops and deleted objects act when the game is already stuck. They write a line to the log. When such a line comes often, look for the cause.
- A check mode (`2`) that reports no difference proves only what was played.

## Tests

- **First line to check after a long test:** did the game run at all until the end? A run that hung after two minutes also has 0 errors.
- Random buttons can leave the game in the pause menu, at the title or in a save screen. Look at the area names in the log.
- Random buttons can also **save the game**. Always use a fresh copy of a card, never the real one.
- A tour of disc 2 needs a save of disc 2 and `PS2X_START_DISC=2`. A save of disc 1 stands at the disc prompt for ever.
- Forced jumps into areas create states that the story never has. Some areas then show nothing (OP_01_U) or go elsewhere. Repeat a fault with a real save before you hunt it.
- In test maps the enemies and scenes differ with each start.

## Scripts

- Backslashes in a shell heredoc disappear. Write Python files with an editor, not through the shell.
- `.cmd` files need CRLF line ends. With LF, labels and long lines fail in odd ways.
- PowerShell variables are the same in upper and lower case: `$G` and `$g` are one.
- `subprocess` with a pipe nobody reads stops the program when the pipe is full. Send output to a file.
- A game started from a tool dies with it, or keeps its files open. Note the process id and end only that one.
- With 8 GB of memory: one compiler or linker at a time beside a running game.
