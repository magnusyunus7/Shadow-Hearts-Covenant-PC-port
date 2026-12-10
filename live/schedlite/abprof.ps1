# abprof.ps1: profiled bench of the schedlite build (on) against PS2X_SCHED_LITE=0 (off: the old
# scheduler event paths), for game-thread shares (ab-<name>.prof, read with the map).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_SCHED_LITE=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-schedlite)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-schedlite.exe -launcher run-schedlite-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-schedlite\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-schedlite\ab-$name.run.log" -Force
  "done $name"
}
