# abprof.ps1: profiled bench of the gifdirect build (on) against PS2X_GIF_DIRECT=0 (off: every GIF
# packet copied), for VU1-worker shares (ab-<name>.prof, read with the map).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_GIF_DIRECT=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-gifdirect)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-gifdirect.exe -launcher run-gifdirect-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-gifdirect\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-gifdirect\ab-$name.run.log" -Force
  "done $name"
}
