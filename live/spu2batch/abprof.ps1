# abprof.ps1: profiled bench of the spu2batch build (on) against PS2X_SPU2_BATCH=0 (off: silent voices
# step once per sample), for game-thread shares (ab-<name>.prof, read with the map).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_SPU2_BATCH=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-spu2batch)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-spu2batch.exe -launcher run-spu2batch-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-spu2batch\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-spu2batch\ab-$name.run.log" -Force
  "done $name"
}
