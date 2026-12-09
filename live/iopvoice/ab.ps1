# ab.ps1: alternating unprofiled bench of the iopvoice build: old = PS2X_IOP_VOICE_SKIP=0 (= iopret),
# voice = as built. Logs ab-<name><round>.run.log; ..\claude-gpubench\battlestat.py summarises them.
param([int]$secs = 200, [int]$rounds = 2, [string[]]$Variants = @('old|PS2X_IOP_VOICE_SKIP=0', 'voice|'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-iopvoice)
$b = "$W\vulkan-prototype\game\bench"
for ($r = 1; $r -le $rounds; $r++) {
  foreach ($v in $Variants) {
    $name, $env = $v.Split('|')
    & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-iopvoice.exe -launcher run-iopvoice-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;$env"
    Start-Sleep 3
    Copy-Item "$b\run.log" "$W\claude-iopvoice\ab-$name$r.run.log" -Force
    "done $name$r"
  }
}
