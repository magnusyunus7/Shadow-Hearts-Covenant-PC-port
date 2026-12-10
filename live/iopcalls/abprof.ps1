# abprof.ps1: profiled bench of the iopcalls build (on) against PS2X_IOP_RESOLVE_CACHE=0 and PS2X_IOP_IOSTEP=0
# (off: gifdirect's IOP calls), for game-thread shares (ab-<name>.prof, read with the map).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_IOP_RESOLVE_CACHE=0;PS2X_IOP_IOSTEP=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-iopcalls)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-iopcalls.exe -launcher run-iopcalls-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-iopcalls\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-iopcalls\ab-$name.run.log" -Force
  "done $name"
}
