# abprof.ps1: alternating profiled bench of the iopvoice build (on) against PS2X_IOP_VOICE_SKIP=0
# (off = iopret), for the game thread's IOP share (..\claude-iopret\gtshare.py <map> <prof>).
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_IOP_VOICE_SKIP=0', 'on2|', 'off2|PS2X_IOP_VOICE_SKIP=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-iopvoice)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-iopvoice.exe -launcher run-iopvoice-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-iopvoice\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-iopvoice\ab-$name.run.log" -Force
  "done $name"
}
