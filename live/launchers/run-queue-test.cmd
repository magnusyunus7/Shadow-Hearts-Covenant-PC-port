@echo off
setlocal
rem Album fix (claude-albumfix): run-clutring-test.cmd plus the game's screen copies done directly. The album's
rem   photo (a VIF1 screen readback at 0x35A7D0) no longer runs old memory as VIF1 commands, and the ring and
rem   menu copies wait for queued drawing. PS2X_STORE_READBACK=0 / PS2X_STORE_DIRECT=0 = as before.
rem Fewer palette waits (claude-clutring): run-vu16m-test.cmd, but the drawing thread loads the palette
rem   itself: a palette just uploaded to the memory queued drawing still writes is taken from the upload,
rem   instead of waiting for all queued drawing; anything else waits as before.
rem   --clut-wait = as before.
set "PS2X_GS_CLUT_SKIP="
set "PS2X_GS_CLUT_FORWARD="
for %%a in (%*) do if /i "%%~a"=="--clut-wait" set "PS2X_GS_CLUT_SKIP=0"
for %%a in (%*) do if /i "%%~a"=="--clut-wait" set "PS2X_GS_CLUT_FORWARD=0"
rem Everything below is run-vu16m-test.cmd.
rem Music speed fix (claude-musicfix): run-vu16-test.cmd, but the IOP timer counter restarts at
rem   the compare match before its handler runs, as on the PS2. The sound driver's 1 ms timer ran
rem   at the wrong rate and the music played too fast. --music-old = as before.
set "PS2X_IOP_TIMER_ZR="
for %%a in (%*) do if /i "%%~a"=="--music-old" set "PS2X_IOP_TIMER_ZR=0"
rem Everything below is run-vu16-test.cmd.
rem More drawing programs on several cores (claude-vu16): run-ownz-test.cmd, but two more VU1 programs
rem   (the ones that hold back the slow forest and street areas) also run on the helper threads.
rem   --vu16-old = only the two programs of run-ownz-test.cmd.
for %%a in (%*) do if /i "%%~a"=="--vu16-old" set "PS2X_VU1_PAR_KEYS=none"
rem Everything below is run-ownz-test.cmd.
rem Feedback draws on several threads (claude-ownz): run-robust-test.cmd, but blur and glow sprites that
rem   read the picture they draw into use the drawing threads when no pixel can read one drawn before it,
rem   and a draw whose alpha test never passes no longer counts as writing depth.
rem   --ownz-old = as before.
for %%a in (%*) do if /i "%%~a"=="--ownz-old" set "PS2X_GS_OWNZ_OLD=1"
rem Everything below is run-robust-test.cmd.
rem Rare failures (claude-robust): run-gsown-test.cmd, but a graphics device failure or a game error
rem   shows a message box instead of closing the window silently, the pad reads as released while
rem   the window is minimized, and the opening text window keeps texts longer than 255 characters.
rem   --robust-old = as before. PS2X_ERROR_BOX=0 = no message box (unattended runs).
for %%a in (%*) do if /i "%%~a"=="--robust-old" set "PS2X_ROBUST_OLD=1"
rem Everything below is run-gsown-test.cmd.
rem Drawing from its own target in the helper ring (claude-gsown): run-vu1mt-test.cmd, but a draw
rem   that reads the picture it draws into (blur, glow) no longer stops the GS thread.
rem   --own-wait = it stops, as before.
set "PS2X_GS_OWN_RING="
for %%a in (%*) do if /i "%%~a"=="--own-wait" set "PS2X_GS_OWN_RING=0"
rem Everything below is run-vu1mt-test.cmd.
rem Drawing programs on several cores (claude-vu1mt): run-safety-test.cmd, but the two VU1 programs
rem   that take most of the time in towns run on three helper threads.
rem   --vu1-one = on one thread as before, --vu1-check = also run as before and compared (slow).
set "PS2X_VU1_PAR="
for %%a in (%*) do if /i "%%~a"=="--vu1-one" set "PS2X_VU1_PAR=0"
for %%a in (%*) do if /i "%%~a"=="--vu1-check" set "PS2X_VU1_PAR=2"
rem Everything below is run-safety-test.cmd.
rem Safer saves (claude-safety): run-printfix-test.cmd, but
rem   - both memory cards are copied to card-backups at start when they changed,
rem   - a save that was cut off no longer makes the game see no saves at all,
rem   - Esc no longer closes the game, and closing the window waits for a save to finish,
rem   - three math functions now give what the game's own code gives.
rem   As before: set PS2X_CARD_BACKUP=0, PS2X_CARD_SAFE=0, PS2X_ESC_QUIT=1, PS2X_VU0_OLD=1
rem   or PS2X_FABS_OLD=1 before starting.
rem Everything below is run-printfix-test.cmd.
rem Menu numbers (claude-printfix): run-disctray-test.cmd, but the second number of a text is right:
rem   menu HP showed "293/  0" and the play time "15:00:35". To get the old numbers:
rem   set PS2X_PRINTF_OLD=1 before starting.
rem Everything below is run-disctray-test.cmd.
rem Disc 2 (claude-disctray): run-gsupload-test.cmd, but Ctrl+F7 at the screen that asks for the other
rem   disc now also tells the game the disc tray was opened; it used to stay on that screen.
rem Everything below is run-gsupload-test.cmd.
rem Texture uploads in drawing order (claude-gsupload): run-logasync-test.cmd, but a texture upload or
rem   GPU sprite that has to wait for earlier drawing no longer stops the GS thread: the drawing
rem   helpers do it when they get there.
rem   The helpers also decode a palette once per run of draws instead of once per triangle and
rem   row band, go straight to their own rows, and the bands are 8 rows instead of 4.
rem   --gs-wait = the GS thread waits, as before.
set "PS2X_GS_RING_OPS="
set "PS2X_GS_BLOCK_SPIN="
set "PS2X_GS_PAL_CACHE="
for %%a in (%*) do if /i "%%~a"=="--gs-wait" set "PS2X_GS_RING_OPS=0"
rem Everything below is run-logasync-test.cmd.
rem Log written in the background (claude-logasync): run-iopaot-test.cmd, but a slow disk write of the
rem   run log no longer stops the game or the picture.
rem   --log-sync = write it as before.
set "PS2X_LOG_ASYNC="
for %%a in (%*) do if /i "%%~a"=="--log-sync" set "PS2X_LOG_ASYNC=0"
rem Everything below is run-iopaot-test.cmd.
rem Translated sound driver (claude-iopaot): run-scan3-test.cmd, but the game's sound driver runs as code
rem   translated ahead of time instead of being interpreted.
rem   --iop-interp = interpret it as before.
set "PS2X_IOP_AOT="
for %%a in (%*) do if /i "%%~a"=="--iop-interp" set "PS2X_IOP_AOT=0"
rem Everything below is run-scan3-test.cmd.
rem Lighter music (claude-scan3): run-vu1all-test.cmd, but the sound driver loop that some areas' music
rem   runs all the time (128 channels tested one by one, one or two in use) skips the unused channels.
rem   --scan3-old = test every channel as before.
set "PS2X_IOP_SCAN3="
set "PS2X_IOP_PROF="
for %%a in (%*) do if /i "%%~a"=="--scan3-old" set "PS2X_IOP_SCAN3=0"
rem Everything below is run-vu1all-test.cmd.
rem All VU1 programs translated (claude-vu1all): run-newprog-test.cmd plus the VU1 programs in the game's
rem   executable that had no translation yet (they ran in the slow interpreter until now). A program that
rem   still has none is saved to vu1-captures\untranslated.bin by itself (no F6 needed).
rem   --no-vu1-all = those programs interpreted again.
set "PS2X_VU1_ALL="
for %%a in (%*) do if /i "%%~a"=="--no-vu1-all" set "PS2X_VU1_ALL=0"
rem Everything below is run-newprog-test.cmd.
rem New translated VU1 program (claude-newprog): run-playlog-test.cmd (logging, F6 recording) plus one more
rem   translated VU1 program, the one that ran in the slow interpreter in the heavy area (entry 0x01e8,
rem   186 pairs). Same results bit for bit as the interpreter on the recordings of that area.
rem   Without it: run-playlog-test.cmd.
rem Everything below is run-playlog-test.cmd.
rem Play logging (claude-playlog): run-vifimg-test.cmd (same speed build) plus:
rem   - the previous C:\shc\research\run.log is kept as playlogs\run-<date-time>.log before the new run
rem     overwrites it;
rem   - every 10 s the run log lists the VU1 programs that took the most time ("[vu1]   program ...");
rem   - F6 in the game window records 96 VU1 runs of the scene on screen into
rem     vu1-captures\scene-<date-time>.bin ("[vu1:sample]" lines say when it starts and is done, a few
rem     seconds); press F6 again for another scene. Only the recorded runs go slower.
rem   --no-capture = no F6 recording; --no-prog-stats = no per-program lines.
if not exist "%~dp0playlogs" mkdir "%~dp0playlogs"
if not exist "%~dp0vu1-captures" mkdir "%~dp0vu1-captures"
if exist "C:\shc\research\run.log" for /f "usebackq delims=" %%t in (`powershell -NoProfile -Command "(Get-Item 'C:\shc\research\run.log').LastWriteTime.ToString('yyyyMMdd-HHmmss')"`) do copy /y "C:\shc\research\run.log" "%~dp0playlogs\run-%%t.log" >nul
set "PLAYLOG_SAMPLE=%~dp0vu1-captures\scene"
set "PS2X_VU1_PROG_STATS=1"
for %%a in (%*) do if /i "%%~a"=="--no-capture" set "PLAYLOG_SAMPLE="
for %%a in (%*) do if /i "%%~a"=="--no-prog-stats" set "PS2X_VU1_PROG_STATS="
rem Everything below is run-vifimg-test.cmd (with PS2X_VU1_KEY_SAMPLE from PLAYLOG_SAMPLE).
rem Texture uploads without a new buffer per piece (claude-vifimg): run-vu1reset-test.cmd, but a
rem   texture upload that goes on in the next VIF1 DIRECT is wrapped in its IMAGE tag in one reused
rem   buffer instead of a new zero-filled vector each time. Same bytes to the GS.
rem   --vif-image-old = a new vector each time as before.
set "PS2X_VIF_IMAGE_BUF="
for %%a in (%*) do if /i "%%~a"=="--vif-image-old" set "PS2X_VIF_IMAGE_BUF=0"
rem Everything below is run-vu1reset-test.cmd.
rem Lighter VU1 run start (claude-vu1reset): run-iopcalls-test.cmd, but each VU1 run clears the
rem   interpreter timing arrays (about 4 KB) only when something may have written them since the
rem   last clear; a translated program that runs to its end writes none of them.
rem   --vu1-reset-old = clear them every run as before.
set "PS2X_VU1_LAZY_RESET="
for %%a in (%*) do if /i "%%~a"=="--vu1-reset-old" set "PS2X_VU1_LAZY_RESET=0"
rem Everything below is run-iopcalls-test.cmd.
rem Lighter IOP calls (claude-iopcalls): run-gifdirect-test.cmd, but the IOP keeps the last answers of
rem   its guest library lookup (sound driver calls into libsd) until a library changes, and the
rem   instruction that ends a fast IOP batch (sound register access, import call) runs at once.
rem   --resolve-walk = look up every call as before; --iostep-old = go round the loop first as before.
set "PS2X_IOP_RESOLVE_CACHE="
set "PS2X_IOP_IOSTEP="
for %%a in (%*) do if /i "%%~a"=="--resolve-walk" set "PS2X_IOP_RESOLVE_CACHE=0"
for %%a in (%*) do if /i "%%~a"=="--iostep-old" set "PS2X_IOP_IOSTEP=0"
rem Everything below is run-gifdirect-test.cmd.
rem GS packets without an extra copy (claude-gifdirect): run-fiopoll-test.cmd, but VU1 and VIF1 DIRECT
rem   packets go from the GIF arbiter to the GS frontend without being copied first when nothing
rem   else is queued (the copy was handed on and dropped straight away).
rem   --gif-copy = copy every packet as before.
set "PS2X_GIF_DIRECT="
for %%a in (%*) do if /i "%%~a"=="--gif-copy" set "PS2X_GIF_DIRECT=0"
rem Everything below is run-fiopoll-test.cmd.
rem Lighter file-module poll (claude-fiopoll): run-schedlite-test.cmd, but the game's IOP file module
rem   looks for new commands every 1 ms instead of every 0.1 ms (its thread woke 10,000 times a
rem   second to find nothing). Commands in progress run back to back as before.
rem   --fio-old = the game's 0.1 ms.
set "PS2X_IOP_FIO_POLL_US="
for %%a in (%*) do if /i "%%~a"=="--fio-old" set "PS2X_IOP_FIO_POLL_US=0"
rem Everything below is run-schedlite-test.cmd.
rem Lighter EE scheduler (claude-schedlite): run-spu2batch-test.cmd, but scheduler passes skip the
rem   event lock, host clock and list scan when no deadline is due or event posted, and due
rem   deadlines are gathered without a heap allocation. Same events in the same order.
rem   --sched-old = the old paths, --sched-check = each skip verified under the lock.
set "PS2X_SCHED_LITE="
for %%a in (%*) do if /i "%%~a"=="--sched-old" set "PS2X_SCHED_LITE=0"
for %%a in (%*) do if /i "%%~a"=="--sched-check" set "PS2X_SCHED_LITE=2"
rem Everything below is run-spu2batch-test.cmd.
rem Lighter sound mixing (claude-spu2batch): run-spu2ref-test.cmd, but silent SPU2 voices step once
rem   per mix call (all its samples at once) instead of once per sample. Same voice states.
rem   --batch-old = once per sample, --batch-check = both, compared.
set "PS2X_SPU2_BATCH="
for %%a in (%*) do if /i "%%~a"=="--batch-old" set "PS2X_SPU2_BATCH=0"
for %%a in (%*) do if /i "%%~a"=="--batch-check" set "PS2X_SPU2_BATCH=2"
rem Everything below is run-spu2ref-test.cmd.
rem Lighter SPU2 access (claude-spu2ref): run-dmarun-test.cmd, but the sound chip object is found
rem   through a kept pointer instead of a start-up-checked static on every access, and the
rem   import library-id test is inlined. Same object, same handlers. --spu2ref-old = the old static.
set "PS2X_SPU2_REF="
for %%a in (%*) do if /i "%%~a"=="--spu2ref-old" set "PS2X_SPU2_REF=0"
rem Everything below is run-dmarun-test.cmd.
rem Fewer DMA copy calls (claude-dmarun): run-libid-test.cmd, but a chain DMA copies contiguous tag
rem   and payload bytes in one go instead of one call per piece. Same bytes in the same order.
rem   --dmarun-old = one copy per piece, --dmarun-check = both, compared.
set "PS2X_DMA_RUN="
for %%a in (%*) do if /i "%%~a"=="--dmarun-old" set "PS2X_DMA_RUN=0"
for %%a in (%*) do if /i "%%~a"=="--dmarun-check" set "PS2X_DMA_RUN=2"
rem Everything below is run-libid-test.cmd.
rem Sound CPU imports by library id (claude-libid): run-heaphint-test.cmd, but an IOP import call
rem   classifies its library name once instead of comparing it with up to 22 names. Same handler.
rem   --libid-old = the name compares, --libid-check = both, compared.
set "PS2X_IOP_LIB_ID="
for %%a in (%*) do if /i "%%~a"=="--libid-old" set "PS2X_IOP_LIB_ID=0"
for %%a in (%*) do if /i "%%~a"=="--libid-check" set "PS2X_IOP_LIB_ID=2"
rem Everything below is run-heaphint-test.cmd.
rem Shorter guest malloc walk (claude-heaphint): run-inline-test.cmd, but the game's malloc starts its
rem   first-fit search at the first free block instead of block 0. Same block chosen.
rem   --hint-old = walk from block 0, --hint-check = verify the hint on every malloc.
set "PS2X_GUEST_HEAP_HINT="
for %%a in (%*) do if /i "%%~a"=="--hint-old" set "PS2X_GUEST_HEAP_HINT=0"
for %%a in (%*) do if /i "%%~a"=="--hint-check" set "PS2X_GUEST_HEAP_HINT=2"
rem Everything below is run-inline-test.cmd.
rem Inlined game-code helpers (claude-inline): run-hotstatic-test.cmd, but the recompiled game code has
rem   its register helpers (Ps2SetGprLow64, Ps2ExtractEpi64/32) inlined
rem   instead of called. Same results. Compiled in: run-hotstatic-test.cmd is the same build without it.
rem Everything below is run-hotstatic-test.cmd.
rem Lighter hot paths (claude-hotstatic): run-onelookup-test.cmd, but settings read on every guest call,
rem   loop checkpoint and sound-CPU step are read once and kept instead of passing a thread-safe
rem   start-up check each time. Same values. --hot-old = the old reads.
set "PS2X_HOT_STATICS="
for %%a in (%*) do if /i "%%~a"=="--hot-old" set "PS2X_HOT_STATICS=0"
rem Everything below is run-onelookup-test.cmd.
rem One lookup per guest call (claude-onelookup): run-spu2silent-test.cmd, but a guest call finds its
rem   target once instead of checking it and then fetching it again. Same function, same dispatch history.
rem   --lookup-old = the old double lookup, --lookup-check = both, compared.
set "PS2X_DISPATCH_ONE_LOOKUP="
for %%a in (%*) do if /i "%%~a"=="--lookup-old" set "PS2X_DISPATCH_ONE_LOOKUP=0"
for %%a in (%*) do if /i "%%~a"=="--lookup-check" set "PS2X_DISPATCH_ONE_LOOKUP=2"
rem Everything below is run-spu2silent-test.cmd.
rem Lighter sound mixing (claude-spu2silent): run-iopfast2-test.cmd, but released SPU2 voices, which
rem   keep stepping through sound RAM for their loop-end flags, move in one go per sample instead of
rem   one position at a time. Same blocks visited, same flags and addresses.
rem   --silent-old = the old stepping, --silent-check = both, compared, --silent-time = alternate and time.
set "PS2X_SPU2_SILENT="
for %%a in (%*) do if /i "%%~a"=="--silent-old" set "PS2X_SPU2_SILENT=0"
for %%a in (%*) do if /i "%%~a"=="--silent-check" set "PS2X_SPU2_SILENT=2"
for %%a in (%*) do if /i "%%~a"=="--silent-time" set "PS2X_SPU2_SILENT=3"
rem Everything below is run-iopfast2-test.cmd.
rem Faster IOP interpreter loop (claude-iopfast2): run-iopvoice-test.cmd, but the IOP fast path
rem   runs its batches with the CPU state in locals and tests the loop-skip addresses with a bit per
rem   RAM word. Same instructions, same results, same instruction counts.
rem   --fast2-old = the old loop, --fast2-check = run both loops on every batch and compare (slower),
rem   --fast2-time = alternate old and new loop and print TSC ticks per IOP instruction for each.
set "PS2X_IOP_FAST2="
for %%a in (%*) do if /i "%%~a"=="--fast2-old" set "PS2X_IOP_FAST2=0"
for %%a in (%*) do if /i "%%~a"=="--fast2-check" set "PS2X_IOP_FAST2=2"
for %%a in (%*) do if /i "%%~a"=="--fast2-time" set "PS2X_IOP_FAST2=3"
rem Everything below is run-iopvoice-test.cmd.
rem Sound driver voice loops skip clear voices (claude-iopvoice): run-iopret-test.cmd, but eight loops
rem   in SDRV_IOP.IRX that test one voice, slot or channel per pass (7 to 13 IOP instructions) move
rem   straight to the next busy one. Registers end as the skipped passes leave them and every
rem   skipped instruction is still counted, so IOP timing is unchanged.
rem   --voice-old = run every pass, --voice-check = predict skips and compare them (slower).
set "PS2X_IOP_VOICE_SKIP="
for %%a in (%*) do if /i "%%~a"=="--voice-old" set "PS2X_IOP_VOICE_SKIP=0"
for %%a in (%*) do if /i "%%~a"=="--voice-check" set "PS2X_IOP_VOICE_SKIP=2"
rem Everything below is run-iopret-test.cmd.
rem Lighter sound CPU calls (claude-iopret): run-vu1reg-test.cmd, but the IOP interpreter fast path
rem   runs plain `jr ra` returns itself instead of handing each one to the slow step(), import
rem   stubs are decoded straight from RAM, and library names are compared without CRT calls.
rem   Same instructions, counts and import calls. --ret-old = old behaviour,
rem   --ret-check = also compare all three with the old code (slower).
set "PS2X_IOP_FAST_RET="
for %%a in (%*) do if /i "%%~a"=="--ret-old" set "PS2X_IOP_FAST_RET=0"
for %%a in (%*) do if /i "%%~a"=="--ret-check" set "PS2X_IOP_FAST_RET=2"
rem Everything below is run-vu1reg-test.cmd.
rem Leaner VU1 programs (claude-vu1reg): run-steady-test.cmd, but the translated VU1 programs skip the
rem   MAC and status flag work nothing reads, and run MAX/MINI/ITOF/FTOI/ABS on all four lanes at
rem   once, with a few lower ops inline. Same results bit for bit (replays identical).
rem   --vu1-old = the old translated programs.
set "PS2X_VU1_REG="
for %%a in (%*) do if /i "%%~a"=="--vu1-old" set "PS2X_VU1_REG=0"
rem Everything below is run-steady-test.cmd.
rem Every game frame on screen, evenly (claude-steady): run-smooth-test.cmd, but each frame the game
rem   flips to waits in the GS frontend until the window has shown it (before, about 1 in 10 was
rem   lost in busy scenes and the rest were shown up to a host frame late).
rem   --flipq-old = old presentation (newest snapshot only).
rem   --pace-display = also hold frames to show them at the spacing of their vblanks.
rem   PS2X_PACE=1 = eased vblank pacing (tried, no gain); PS2X_VBLANK_MAX_DEBT_US = debt limit in us.
set "PS2X_FLIP_QUEUE="
set "PS2X_FRAME_PACE=0"
set "PS2X_PACE="
set "PS2X_VBLANK_MAX_DEBT_US="
for %%a in (%*) do if /i "%%~a"=="--flipq-old" set "PS2X_FLIP_QUEUE=0"
for %%a in (%*) do if /i "%%~a"=="--pace-display" set "PS2X_FRAME_PACE="
rem Everything below is run-smooth-test.cmd.
rem Steadier music in slow scenes (claude-smoothaudio): run-darkbat-test.cmd, but when the game runs
rem   slower than real time the music tempo eases (at most 0.5 per second) instead of following every
rem   swing, and comes back to normal gradually. --audio-old = old tempo control.
set "PS2X_AUDIO_SMOOTH="
set "PS2X_AUDIO_SMOOTH_SEC="
set "PS2X_AUDIO_SMOOTH_SLEW="
for %%a in (%*) do if /i "%%~a"=="--audio-old" set "PS2X_AUDIO_SMOOTH=0"
rem Everything below is run-darkbat-test.cmd.
rem Dark-area battles (claude-darkbat): run-nolog2-test.cmd plus three translated VU1 programs that the
rem   battles after the lantern ran in the interpreter (12-17 fps). Also: Timer 0 no longer races ahead
rem   to catch up after a slowdown (PS2X_EE_TIMER_REALTIME=0): a slow stretch plays slower instead of
rem   speeding up afterwards. --catchup = real-time catch-up on again (as in run-nolog2-test.cmd).
set "DARKBAT_REALTIME=0"
for %%a in (%*) do if /i "%%~a"=="--catchup" set "DARKBAT_REALTIME="
rem Everything below is run-nolog2-test.cmd.
rem Lighter game code (claude-nolog, second build): run-present-test.cmd, but the recompiled game functions no
rem   longer check the per-call trace switch (PS2X_FNTRACE) on entry and exit. This is compiled in:
rem   run-present-test.cmd is the same build with the checks.
rem Everything below is run-present-test.cmd.
rem Smoother busy menus (claude-present): run-menusprite-test.cmd, but the screen no longer waits for
rem   the GS state lock while the thread feeding the GS sleeps holding it (the game drew ~45 frames per
rem   second in the save-point menu, only ~10 reached the screen). PS2X_PRESENT_NOWAIT=0 or
rem   --present-old = old.
set "PS2X_PRESENT_NOWAIT="
if /i "%~1"=="--present-old" set "PS2X_PRESENT_NOWAIT=0"
rem Everything below is run-menusprite-test.cmd.
rem Faster in-game menu (claude-menusprite): run-rtsmooth-test.cmd, but textured sprites look up
rem   their texel columns, rows and filter weights from tables made once per draw instead of per pixel,
rem   and the GS thread draws waiting row strips itself when it must wait for the draw helpers (same
rem   pixels). PS2X_GS_SPRITE_TAB=0 / PS2X_GS_FENCE_STEAL=0 turn them off; --menu-old = both off.
set "PS2X_GS_SPRITE_TAB="
set "PS2X_GS_FENCE_STEAL="
if /i "%~1"=="--menu-old" set "PS2X_GS_SPRITE_TAB=0"
if /i "%~1"=="--menu-old" set "PS2X_GS_FENCE_STEAL=0"
rem Everything below is run-rtsmooth-test.cmd.
rem Gentler game clock catch-up (claude-rtsmooth): run-timerbatch-test.cmd, but when the emulator
rem   falls behind, Timer 0 (ring hand, battle motion, menu cursors) follows a running average instead
rem   of jumping every 0.1 s, so the game clock no longer runs in spurts. PS2X_EE_TIMER_RT_SMOOTH=0 (or
rem   --no-smooth) = old.
set "PS2X_EE_TIMER_RT_SMOOTH="
if /i "%~1"=="--no-smooth" set "PS2X_EE_TIMER_RT_SMOOTH=0"
rem Everything below is run-timerbatch-test.cmd.
rem EE timer batching back on (claude-timerbatch): run-iopscan-test.cmd (same exe), but EE timer
rem   cycles are added up and applied when the next timer interrupt is due or a timer register is
rem   used, instead of at every checkpoint (about 6% of the game thread in battles). It was turned
rem   off on Dec 4 as a suspect for two stalls that were later traced to other causes and fixed.
rem   --no-batch = off again (old).
set "SHC_TIMER_BATCH="
if /i "%~1"=="--no-batch" set "SHC_TIMER_BATCH=0"
rem Everything below is run-iopscan-test.cmd.
rem Lighter sound driver (claude-iopscan): the shard build (run-shard-test.cmd), but the sound
rem   driver loops that look at all 128 channels jump over channels with nothing to do (about a
rem   third of all sound-chip instructions). Same emulated timing. PS2X_IOP_SCAN_SKIP=0 (or
rem   --no-scan) = old, =2 = check mode.
set "PS2X_IOP_SCAN_SKIP="
if /i "%~1"=="--no-scan" set "PS2X_IOP_SCAN_SKIP=0"
rem Everything below is run-shard-test.cmd.
rem Shatter pieces on the GS helpers (claude-shardsplit): the gifpool build (run-gifpool-test.cmd),
rem   but draws that only seem to read their own target (the battle-start shatter: about 2000
rem   pieces cut from the saved screen) are drawn by the helper threads when the texels they can
rem   reach miss the pages they write. Same pixels. PS2X_GS_SHARD_SPLIT=0 (or --no-shard) = old.
set "PS2X_GS_SHARD_SPLIT="
if /i "%~1"=="--no-shard" set "PS2X_GS_SHARD_SPLIT=0"
rem Everything below is run-gifpool-test.cmd.
rem Reused GIF packet buffers (claude-gifpool): the heapfast build (run-heapfast-test.cmd), but
rem   the GIF arbiter reuses packet buffers instead of allocating and freeing one per packet
rem   (about 2% of the VU1 worker in cutscenes). Same packets. PS2X_GIF_POOL=0 (or --no-pool) = old.
set "PS2X_GIF_POOL="
if /i "%~1"=="--no-pool" set "PS2X_GIF_POOL=0"
rem Everything below is run-heapfast-test.cmd.
rem Lighter game thread for battles (claude-heapfast): the gsbattle build (run-gsbattle-test.cmd),
rem   but freeing game memory finds the block by binary search and merges it only with its two
rem   neighbours, allocating splits the block in place (one list shift instead of two), and the
rem   EE timer option switches are read from plain globals. Same heap layout, same addresses.
rem   PS2X_GUEST_HEAP_FAST=0 = old heap code (=2 = checked mode), PS2X_EE_TIMER_FLAG_CACHE=0 =
rem   old switch reads; --heap-old = both old.
set "PS2X_GUEST_HEAP_FAST="
set "PS2X_EE_TIMER_FLAG_CACHE="
if /i "%~1"=="--heap-old" (set "PS2X_GUEST_HEAP_FAST=0" & set "PS2X_EE_TIMER_FLAG_CACHE=0")
rem Everything below is run-gsbattle-test.cmd.
rem Lighter GS thread (claude-gsbattle): the cdseek build (run-cdseek-test.cmd), but the GS thread
rem   (the limit in battles and towns) does less: finished command batches are freed by a helper
rem   thread, CLUT (palette) loads reuse their VRAM addresses per palette (claude-clutfast),
rem   palette-format uploads of 16384+ pixels (was 65536+) use several threads, the page footprint
rem   of a draw is reused while the draw state is unchanged, and sprites under 65536 pixels are
rem   drawn by the CPU helpers instead of waiting for the GPU. Same pictures.
rem   Off one by one: PS2X_GS_REAP=0, PS2X_GS_CLUT_FAST=0, PS2X_GS_UPLOAD_PAR_MIN=65536,
rem   PS2X_GS_FOOT_CACHE=0, PS2X_GS_GPU_MIN_PIXELS=0; --gs-old = all five off.
set "PS2X_GS_REAP="
set "PS2X_GS_CLUT_FAST="
set "PS2X_GS_UPLOAD_PAR_MIN="
set "PS2X_GS_FOOT_CACHE="
if /i "%~1"=="--gs-old" (set "PS2X_GS_REAP=0" & set "PS2X_GS_CLUT_FAST=0" & set "PS2X_GS_UPLOAD_PAR_MIN=65536" & set "PS2X_GS_FOOT_CACHE=0")
rem Everything below is run-cdseek-test.cmd.
rem IOP CD callback fix (claude-cdseek): the dsrumble build (run-dsrumble-test.cmd) with the fix for
rem   battles that start with no characters (camera spinning, sound playing). The game's file module
rem   (FIO.IRX) starts a disc seek and only then records that it is waiting for it; the port signalled
rem   "seek done" 128 IOP cycles later, so when anything ran in between the signal came first, was
rem   overwritten, and every later file load (the battle character models) waited forever.
rem   CD "done" callbacks now wait until the thread that started the command has run on a little
rem   (or ~27 ms). set PS2X_IOP_CD_GATE=0 for the old behaviour. Same options as run-dsrumble-test.cmd.
rem Everything below is run-dsrumble-test.cmd.
rem Controller vibration for PlayStation pads (claude-dsrumble): the discswap2 build with vibration for
rem   XInput pads and, with no driver or Steam Input, a DualShock 4 / DualSense on USB through its own
rem   HID report. Bluetooth only with PS2X_PAD_RUMBLE_BT=1 (it can stop the buttons working).
rem   rumble-test.exe checks the vibration without the game. Same options as run-discswap2-test.cmd.
rem Everything below is run-discswap2-test.cmd.
rem Disc change (claude-discswap, discswap2 = change also applied at every pad read): the rumble build (run-rumble-test.cmd) with disc changes. When the
rem   game asks for the other disc, press Ctrl+F7 in the game window. Disc 2 is the disc 1 paths with
rem   "Disc 1" -> "Disc 2" and "disc1" -> "disc2"; set PS2X_CD_IMAGE_2 / PS2X_CD_ROOT_2 to override.
rem   set PS2X_START_DISC=2 to start on disc 2. Same options as run-rumble-test.cmd.
rem Everything below is run-rumble-test.cmd.
rem Controller vibration (claude-rumble): the stickfix build (run-stickfix-test.cmd) with the game's
rem   vibration sent to an XInput controller (scePadSetActAlign/SetActDirect were empty stubs).
rem   set PS2X_PAD_RUMBLE=0 to turn it off, PS2X_PAD_RUMBLE_SCALE=50 for half strength.
rem   Same options as run-stickfix-test.cmd.
rem Everything below is run-stickfix-test.cmd.
rem Controller stick fix (claude-stickfix): the entryfix build (run-entryfix-test.cmd) with full-range
rem   diagonal stick pushes. PC sticks read about 0.71 per axis at a full diagonal push, so the
rem   character only walked; the round stick range is now mapped onto the square PS2 range.
rem   set PS2X_PAD_SQUARE=0 for the old conversion. Same options as run-entryfix-test.cmd.
rem Everything below is run-entryfix-test.cmd.
rem Main-program entry fix (claude-mainentry): the thunkfix build (run-thunkfix-test.cmd) plus a code
rem   entry at 0x290f70. FIELD code (0x4d56e0) hands 0x290f70 to an array-construct helper as the
rem   constructor of 3 objects; the port had no entry there (folded into 0x290f60), so reaching that
rem   code would freeze the game like the town freeze. Found by scanning every pointer into code
rem   (claude-ovlscan). Same options as run-thunkfix-test.cmd.
rem Everything below is run-thunkfix-test.cmd.
rem Town freeze fix (thunk-entry): the gtlite build (run-gtlite-test.cmd) with 58 more FIELD overlay
rem   entry points. The game froze in a town calling 0x513600 through a vtable (JALR from 0x409f44):
rem   a C++ "this" adjustor thunk after the end of 0x513550 that the port had no entry for
rem   ([guest-branch:missing-target] ... target=0x513600). A scan of the overlay found 57 more such
rem   thunks without an entry (a0 -= 0x24, field object classes); all 58 now have one. Same options
rem   as run-gtlite-test.cmd.
rem Everything below is run-gtlite-test.cmd.
rem Lighter game thread (claude-gtlite): the iopfast build (run-iopfast-test.cmd) plus two small
rem   savings on the game thread, each with an off switch:
rem   PS2X_SPU2_LOCK_SKIP=0   take the SPU2 audio lock at every EE checkpoint again (now only when
rem                           a 48 kHz frame is due, every 6144 EE cycles; same audio)
rem   PS2X_PROBE_STAT_MS=0    live probe checks probe.txt at every guest frame again (now at most
rem                           every 250 ms; edits are picked up within a quarter second)
rem   --no-lite turns both off (= run-iopfast-test.cmd).
set "PS2X_SPU2_LOCK_SKIP="
set "PS2X_PROBE_STAT_MS="
if /i "%~1"=="--no-lite" (
  set "PS2X_SPU2_LOCK_SKIP=0"
  set "PS2X_PROBE_STAT_MS=0"
)
rem Everything below is run-iopfast-test.cmd.
rem IOP fast path (claude-iopfast): the speedpack build (run-speedpack-test.cmd), but the IOP
rem   (sound CPU) interpreter runs plain instructions (arithmetic, branches, RAM loads/stores)
rem   through a lean inline loop; imports, COP0, exceptions, I/O and interrupts still go through
rem   the old step. Same instruction counts and event order as before.
rem   PS2X_IOP_FAST=0 (or --no-fast) turns it off (= run-speedpack-test.cmd).
rem   PS2X_IOP_FAST_CHECK=1 (or --check) runs every fast instruction both ways and compares (slow).
set "PS2X_IOP_FAST="
set "PS2X_IOP_FAST_CHECK="
if /i "%~1"=="--no-fast" set "PS2X_IOP_FAST=0"
if /i "%~1"=="--check" set "PS2X_IOP_FAST_CHECK=1"
rem Everything below is run-speedpack-test.cmd.
rem Speed pack (claude-speedpack): the titlesimd build (run-titlesimd-test.cmd) plus six exact
rem   speed-ups, each with its own off switch (set to 0):
rem   PS2X_GS_SNAP_SLOTS   VBlank snapshot in three buffers (GS thread never waits for the window)
rem   PS2X_GS_UPLOAD_SIMD  4/8-bit texture uploads 8 pixels at a time
rem   PS2X_DMA_POOL        DMA buffers for the VU1/GIF worker reused
rem   PS2X_IOP_TRIM        lighter IOP (sound CPU) interpreter loop
rem   PS2X_VIF_BULK        VIF1 UNPACK commands in one pass (PS2X_VIF_BULK_CHECK=1 compares)
rem   PS2X_VU1_KICK_BULK   XGKICK transfers catch up in runs of qwords
rem   --all-off turns all six off (= run-titlesimd-test.cmd).
set "PS2X_GS_SNAP_SLOTS="
set "PS2X_GS_UPLOAD_SIMD="
set "PS2X_DMA_POOL="
set "PS2X_IOP_TRIM="
set "PS2X_VIF_BULK="
set "PS2X_VU1_KICK_BULK="
set "PS2X_VIF_BULK_CHECK="
if /i "%~1"=="--all-off" (
  set "PS2X_GS_SNAP_SLOTS=0"
  set "PS2X_GS_UPLOAD_SIMD=0"
  set "PS2X_DMA_POOL=0"
  set "PS2X_IOP_TRIM=0"
  set "PS2X_VIF_BULK=0"
  set "PS2X_VU1_KICK_BULK=0"
)
rem Everything below is run-titlesimd-test.cmd.
rem Faster GS triangle drawing (claude-titlesimd): the gy-seam build (run-gyseam-test.cmd), but
rem   the GS helper threads fill triangles 8 pixels at a time (AVX2) and read 4-bit palette
rem   textures (the title screen emblem layers) without the generic sampler. Same picture
rem   (checked on all saved GS captures).
rem   PS2X_GS_SIMD_TRI=0 (or --no-simd) turns the 8-pixel part off; PS2X_GS_T4_FAST=0 the 4-bit
rem   palette part.
set "PS2X_GS_SIMD_TRI="
set "PS2X_GS_T4_FAST="
if /i "%~1"=="--no-simd" set "PS2X_GS_SIMD_TRI=0"
rem Everything below is run-gyseam-test.cmd.
rem Graveyard intro fix (gy-seam): the gy-entry build (run-gyentry-test.cmd) with a floor seam
rem   tolerance in the FIELD point-in-triangle test 0x505850. Entering the Graveyard, Yuri's first
rem   steps from the spawn land 5e-8 left of the line where two floor triangles meet; with the PC's
rem   float results neither triangle counted the point, so every step was undone, he stayed in the
rem   exit zone and the game sent him back to AZ. An edge test now passes down to -1e-5 rad.
rem   PS2X_GY_SEAM=0 (or --no-seam) turns it off (= run-gyentry-test.cmd).
set "PS2X_GY_SEAM="
if /i "%~1"=="--no-seam" set "PS2X_GY_SEAM=0"
rem Everything below is run-gyentry-test.cmd.
rem Graveyard freeze fix (gy-entry): the gsasync2 build (run-gsasync2-test.cmd) with one more FIELD
rem   overlay entry point, 0x4ecd30. Entering the Graveyard called that function and the port had no
rem   code for it, so the game stopped. --gs-sync works as in run-gsasync2-test.cmd.
rem Everything below is run-gsasync2-test.cmd.
rem Pipelined GS drawing (claude-gsasync2): the spellstall build, but the GS thread no longer draws
rem   its own share of each run of draws and waits for the helpers. Runs go to 32 row strips that
rem   any helper draws while the GS thread moves on; it only waits when a later command reads or
rem   writes VRAM a queued draw touches. Same picture (checked on all saved GS captures).
rem   PS2X_GS_ASYNC=0 (or --gs-sync) turns it off (= run-spellstall-test.cmd).
set "PS2X_GS_ASYNC="
set "PS2X_GS_ASYNC_DEFER="
set "PS2X_GS_SPIN="
if /i "%~1"=="--gs-sync" set "PS2X_GS_ASYNC=0"
rem Everything below is run-spellstall-test.cmd.
rem Spell stall fix (claude-spellstall): the fusion558 build, but the attack-stall recovery also
rem   covers spells (attack flags 0x61, seen on an enemy petrify spell stuck at 2 of 3 hits).
rem   PS2X_SHC_ATTACK_RECOVERY_SPELL=0 turns this part off.
set "PS2X_SHC_ATTACK_RECOVERY_SPELL="
rem Everything below is run-fusion558-test.cmd.
rem Attack-stall recovery fix (claude-fusion558): the tickbudget build, but the existing recovery for
rem   an attack whose last hit event never arrives (battle stuck, attacker back in idle pose) also
rem   fires when the attacker still has its own attack effect attached (seen with Yuri's Fusion,
rem   3 of 4 hits). Logs "[fusion-recovery] ... effects=...". PS2X_SHC_ATTACK_RECOVERY_LIST=0 = old
rem   check; PS2X_SHC_ATTACK_RECOVERY=0 = recovery only for Fusion.
set "PS2X_SHC_ATTACK_RECOVERY_LIST="
if /i "%~1"=="--no-fix" set "PS2X_SHC_ATTACK_RECOVERY_LIST=0"
rem Everything below is run-tickbudget-test.cmd.
rem Sound tick fix (claude-tickbudget): the eetimer2 build, but IOP timer callbacks get 20,000,000
rem   instructions instead of 100,000. The sound driver's sequencer tick (timer 5) sometimes needs
rem   more; it was then restarted from the top at every fire and never finished (game frozen), or
rem   with the old handling left a garbage interval (music stuck or silent). Callbacks over
rem   100,000 instructions are logged ("[iop-timer] long handler"). PS2X_IOP_TIMER_BUDGET=100000
rem   = the old allowance.
set "PS2X_IOP_TIMER_BUDGET="
rem Everything below is run-eetimer2-test.cmd.
rem Faster EE timer update (claude-eetimer2): the idle2 build, but the EE timer update that runs at
rem   every recompiled checkpoint is cheaper (cached GIF_STAT register, shift instead of 128-bit
rem   multiply/divide for bus-clocked timers). Same counts and interrupts as before.
rem   PS2X_EE_TIMER_FAST=0 turns it off; --no-fix turns off both this and the idle2 change.
set "PS2X_EE_TIMER_FAST="
if /i "%~1"=="--no-fix" set "PS2X_EE_TIMER_FAST=0"
rem Everything below is run-idle2-test.cmd.
rem Flip-wait idle skip (claude-idle2): the sndtimer build, but the frame loop's second wait for
rem   the next vblank (0x40A2D0, until the vblank handler clears "flip pending") gets the same idle
rem   skip as the first one: each pass credits 16384 EE cycles instead of 32, so emulated time
rem   reaches the vblank without thousands of tiny steps. Vblanks stay paced to real time.
rem   PS2X_SHC_IDLE_SKIP2=0 turns it off (= run-sndtimer-test.cmd).
set "PS2X_SHC_IDLE_SKIP2="
if /i "%~1"=="--no-fix" set "PS2X_SHC_IDLE_SKIP2=0"
rem Everything below is run-sndtimer-test.cmd.
rem Sound timer fix (claude-sndtimer): the audiodiag build, but an IOP timer callback that does not
rem   return (instruction budget used up, or it yielded) keeps its timer running; before, its leftover
rem   v0 could stop the sound driver's timer for good (music notes hang, then silence). Logs
rem   "[iop-timer]" / "[iop-intr]" lines. PS2X_IOP_TIMER_KEEP=0 = old behaviour.
set "PS2X_IOP_TIMER_KEEP=1"
rem Everything below is run-audiodiag-test.cmd.
rem Audio diagnostics (claude-audiodiag): the vu1v2 build plus one "[spu2]" line in the run log
rem   every 2 s of game sound: notes started, voices sounding, peak levels before and after the
rem   master volumes, streamed music data queued/played, volume registers. Sound is unchanged.
rem Everything below is run-vu1v2-test.cmd.
rem VU1 translator redesign (claude-vu1v2): the gsfront build with VU1 programs that check the
rem   cycle budget once per stretch of instructions instead of on every one, keep the cycle
rem   counter in a local and inline simple lower ops and the FMAC fast path (same results,
rem   ~1.4x faster VU1 code offline). PS2X_VU1_AOT=0 turns translation off.
rem Everything below is run-gsfront-test.cmd.
rem GS front thread (claude-gsfront): the timing build, but the VU1 worker thread no longer
rem   processes GS packets itself; it hands them, in order, to one more thread, so the two run
rem   side by side in busy scenes (PS2X_GSFRONT=0 turns it off).
rem Everything below is run-timing-test.cmd.
rem Timing fix (claude-timing): the vudim build plus
rem   bounded vblank debt: vblanks missed while the game ran slower than real time are no longer
rem   replayed later as a fast-forward (up to ~200 vblanks/s); PS2X_VBLANK_MAX_DEBT=0 = old catch-up
rem   idle skip back ON (with the debt bounded it no longer fast-forwards); EE timer batching stays OFF
rem   live probe also rechecks probe.txt every half second (works in a frozen game) and has "now" rules
rem Everything below is run-vudim-test.cmd.
rem Dim-area speed-up (claude-vudim): the lantern build plus two more translated VU1 programs,
rem   dumped in the dark area after the lantern (it ran a new 0x1e8 program in the interpreter).
rem   PS2X_VU1_AOT=0 turns all VU1 translation off. Everything below is run-lantern-test.cmd.
rem Lantern fix (lantern-entry): the gstitle build with one more FIELD overlay entry point,
rem   0x514320. The main program calls it right after you get the lantern (dark area); the port
rem   had folded it into 0x513a70 with no entry, so the main thread stopped and the game froze.
rem Idle skip and EE timer batching are OFF here (they are suspected of the sound-driver freeze
rem   and the battle with no characters). Everything below is run-gstitle-test.cmd.
rem Fast build + title screen and picture fixes (claude-gstitle): run-fast-test.cmd plus
rem   title screen speed-up: large palette texture uploads written by several threads, palette
rem   texture reads inlined (PS2X_GS_TITLE_FAST=0 turns both off)
rem   full-resolution picture: interlaced output shown with all 448 lines instead of alternating
rem   224, which also removes the one-line up/down shake (PS2X_PRESENT_FIELDS=1 = old output)
rem The fast build (claude-vifunpack) is the exitloop build plus four speed-ups, each with an
rem off switch. About 40% faster in the Southampton field (20.7 -> ~29 guest vblanks/s):
rem   F9 flip history off (PS2X_GSDUMP_HISTORY=0 below; set 90 to get F9 history back, ~13% slower)
rem   GS command queue 4096 instead of 512 (PS2X_GS_QUEUE_FORCE below; empty it for 512)
rem   vblank-wait idle skip (PS2X_SHC_IDLE_SKIP=0 turns it off)
rem   EE timer batching (PS2X_EE_TIMER_BATCH=0 turns it off)
rem   faster VIF1 UNPACK lane loop (PS2X_VIF_UNPACK_FAST=0 turns it off)
rem Field trigger zone logging is off here (PS2X_ZONE_LOG=1 turns it back on).
rem Graveyard return fix: a story entry into GY_00_D records the map left, so the Graveyard exit
rem goes back to it instead of reloading the Graveyard. PS2X_GY_RETURN_FIX=0 turns it off.
rem Live probe: edit probe.txt while the game runs; results go to probe.log (see live_probe.h).
set "PS2X_AUDIO_STRETCH="
set "PS2X_AUDIO_TARGET_MS=180"
set "PS2X_AUDIO_STATS=1"
set "PS2X_SPU2_REALTIME="
set "PS2X_SPU2="
set "PS2X_GS_FASTRAST="
set "PS2X_GS_OWNPAR="
set "PS2X_GS_OWNPAR_MIN="
rem claude-wake: strips of 16 rows (was 8): each triangle is set up again in every strip it touches.
set "PS2X_GS_BAND_SHIFT=4"
set "PS2X_GS_GPU_MIN_PIXELS="
if /i "%~1"=="--gs-old" set "PS2X_GS_GPU_MIN_PIXELS=0"
set "PS2X_SHC_SYNCPATH_NOWAIT="
set "PS2X_SHC_SHATTER_SIGNAL="
set "PS2X_GSDUMP_HISTORY=0"
set "PS2X_GS_QUEUE_FORCE=4096"
set "PS2X_SHC_IDLE_SKIP="
set "PS2X_EE_TIMER_BATCH=%SHC_TIMER_BATCH%"
set "PS2X_VIF_UNPACK_FAST="
set "PS2X_MTVU="
set "PS2X_MTVU_STRICT="
set "PS2X_MTVU_AHEAD="
set "PS2X_VU1_FAST="
set "PS2X_VU1_AOT="
set "PS2X_VU1_AOT_DUMP=%~dp0vu1-captures\untranslated.bin"
set "PS2X_VU1_AOT_VERIFY="
set "PS2X_VU1_AOT_VERIFY_KEY="
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY=%~dp0vu1-aot-verify.bin"
if /i "%~1"=="--verify-key" set "PS2X_VU1_AOT_VERIFY_KEY=1"
set "PS2X_VU1_KEY_SAMPLE=%PLAYLOG_SAMPLE%"
set "PS2X_GS_CSR_REV="
set "PS2X_EE_TIMER_REALTIME=%DARKBAT_REALTIME%"
set "PS2X_ZONE_LOG=0"
set "PS2X_PROBE_FILE=%~dp0probe.txt"
set "PS2X_PROBE_LOG=%~dp0probe.log"
set "SHC_RUNNER_OVERRIDE=%~dp0ps2EntryRunner.vulkan-queue.exe"
if not defined PS2X_MUSIC_STOP_LOG set "PS2X_MUSIC_STOP_LOG=1"
echo Fast runner + title speed-up + full-resolution picture (claude-gstitle)
call "%~dp0run-vulkan-test.cmd" --fusion-test
exit /b %ERRORLEVEL%
