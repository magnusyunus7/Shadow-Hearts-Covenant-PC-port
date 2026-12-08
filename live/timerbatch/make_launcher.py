# Writes run-timerbatch-test.cmd: run-iopscan-test.cmd (same exe) with EE timer batching back on.
#
# Batching (claude-eetimer, PS2_MEMORY.cpp) was turned off on 2026-12-04 only as a suspect for two
# stalls: a battle without characters (later traced to the CD seek callback race, fixed in cdseek)
# and a field freeze polling the sound driver (matches the sound driver tick overrun fixed in
# tickbudget). The idle skip, the other suspect, has been back on since; batching never was.
# Battle bench (subway save): advanceEeTimers 7.3% -> 1.5% of the game thread, game thread busy
# 83% -> 70%; the battle then waits on the VU1 worker instead. --no-batch = off again (old).
from pathlib import Path

game = Path(__file__).resolve().parent.parent / 'vulkan-prototype' / 'game'
base = (game / 'run-iopscan-test.cmd').read_bytes().decode('ascii')
lines = base.split('\r\n')
assert lines[0] == '@echo off' and lines[1] == 'setlocal', lines[:2]
body = '\r\n'.join(lines[2:])
old = 'set "PS2X_EE_TIMER_BATCH=0"'
assert body.count(old) == 1, old
body = body.replace(old, 'set "PS2X_EE_TIMER_BATCH=%SHC_TIMER_BATCH%"')
header = [
    '@echo off',
    'setlocal',
    'rem EE timer batching back on (claude-timerbatch): run-iopscan-test.cmd (same exe), but EE timer',
    'rem   cycles are added up and applied when the next timer interrupt is due or a timer register is',
    'rem   used, instead of at every checkpoint (about 6% of the game thread in battles). It was turned',
    'rem   off on Dec 4 as a suspect for two stalls that were later traced to other causes and fixed.',
    'rem   --no-batch = off again (old).',
    'set "SHC_TIMER_BATCH="',
    'if /i "%~1"=="--no-batch" set "SHC_TIMER_BATCH=0"',
    'rem Everything below is run-iopscan-test.cmd.',
]
(game / 'run-timerbatch-test.cmd').write_bytes(('\r\n'.join(header) + '\r\n' + body).encode('ascii'))
print('Wrote', game / 'run-timerbatch-test.cmd')
