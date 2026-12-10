# abprof.ps1: profiled bench of the dmarun build with its three changes on (heap hint, IOP library id,
# DMA runs) against all three off (PS2X_GUEST_HEAP_HINT=0, PS2X_IOP_LIB_ID=0, PS2X_DMA_RUN=0), for
# game-thread shares (ab-<name>.prof, read with the map). The inlined game code is in both.
param([int]$secs = 200, [string[]]$Variants = @('on|', 'off|PS2X_GUEST_HEAP_HINT=0;PS2X_IOP_LIB_ID=0;PS2X_DMA_RUN=0'))
$W = Split-Path $PSScriptRoot -Parent   # the work folder (this script sits in work\claude-dmarun)
$b = "$W\vulkan-prototype\game\bench"
foreach ($v in $Variants) {
  $name, $env = $v.Split('|')
  & "$W\claude-padscript\bench.ps1" -secs $secs -exe ps2EntryRunner.vulkan-dmarun.exe -launcher run-dmarun-test.cmd -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_PROFILE=$W\claude-dmarun\ab-$name.prof;$env"
  Start-Sleep 3
  Copy-Item "$b\run.log" "$W\claude-dmarun\ab-$name.run.log" -Force
  "done $name"
}
