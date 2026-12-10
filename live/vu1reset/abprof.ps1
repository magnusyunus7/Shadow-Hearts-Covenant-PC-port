# abprof.ps1: profiled bench of the vu1reset build (on) against PS2X_VU1_LAZY_RESET=0 (off: VU1 scheduler
# arrays cleared every run), for VU1-worker shares (ab-<name>.prof, read with the map).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_VU1_LAZY_RESET=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-vu1reset)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-vu1reset.exe -launcher run-vu1reset-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-vu1reset\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-vu1reset\ab-$name.run.log" -Force
  "done $name"
}
