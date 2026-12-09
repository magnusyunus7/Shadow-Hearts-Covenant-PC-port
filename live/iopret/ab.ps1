# ab.ps1: alternating bench of the iopret build, plain function returns in the IOP fast path (on)
# against PS2X_IOP_FAST_RET=0 (off), each run profiled (ab-<name>.prof) for the game thread's IOP share.
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_IOP_FAST_RET=0', 'on2|', 'off2|PS2X_IOP_FAST_RET=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-iopret)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-iopret.exe -launcher run-iopret-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-iopret\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-iopret\ab-$name.run.log" -Force
  "done $name"
}
