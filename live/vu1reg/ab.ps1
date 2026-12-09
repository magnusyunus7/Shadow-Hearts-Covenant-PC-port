param([int]$secs = 150, [string[]]$Variants = @('on|', 'off|PS2X_VU1_REG=0', 'on2|', 'off2|PS2X_VU1_REG=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-vu1reg)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-vu1reg.exe -launcher run-vu1reg-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-vu1reg\ab-$name.run.log" -Force
  "done $name"
}
