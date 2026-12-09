# ab.ps1: alternating bench of the iopret build, without the profiler (it slows the game and
# inflates the GS thread's GPU waits). Variants: base = PS2X_IOP_FAST_RET=0 (= vu1reg), ret = the
# iopret build as is, cpu = ret plus every sprite drawn by the CPU helpers
# (PS2X_GS_GPU_MIN_PIXELS=1000000; default 65536 sends larger sprites to the GPU).
# battlestat.py <logs> summarises field and battle frame rates.
param([int]$secs = 200, [int]$rounds = 2,
      [string[]]$Variants = @('base|PS2X_IOP_FAST_RET=0', 'ret|', 'cpu|PS2X_GS_GPU_MIN_PIXELS=1000000'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-gpubench)
$b = "$W\vulkan-prototype\game\bench"
for ($r = 1; $r -le $rounds; $r++) {
  foreach ($v in $Variants) {
    $name, $env = $v.Split('|')
    & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-iopret.exe -launcher run-iopret-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;$env"
    Start-Sleep 3
    Copy-Item "$b\run.log" "$W\claude-gpubench\ab-$name$r.run.log" -Force
    "done $name$r"
  }
}
