# grab.ps1 -i <save> -tag T -at 75,90 [-launcher ..] [-extra ..]: plays a save like soak2 (seed 1) and takes F9 captures at those seconds
param([int]$i=13,[string]$tag='g',[int[]]$at=@(78,95,200),[int]$secs=215,[int]$seed=1,[switch]$roam,[string]$exe='ps2EntryRunner.vulkan-vu1mt.exe',[string]$launcher='run-vu1mt-test.cmd',[string]$extra='PS2X_CARD_BACKUP=0')
$W=(Resolve-Path "$PSScriptRoot\..").Path; $G="$W\vulkan-prototype\game"; $A=$PSScriptRoot
if (Get-Process ps2Entry*,cs2 -ErrorAction SilentlyContinue) { 'GAME RUNNING, stopping'; exit 1 }
$all = @(Get-ChildItem "$G\test-card\mc0\BASLUS-21041-SH2\SH2-0*") + @(Get-ChildItem "$G\test-card\mc1\BASLUS-21041-SH2\SH2-0*")
$name="$tag-$i"; $card="$A\card-$name\mc0"; New-Item -ItemType Directory -Force $card | Out-Null
if (-not (Test-Path "$card\BASLUS-21041-SH2")) { Copy-Item -Recurse "$G\bench\card-1211\mc0\BASLUS-21041-SH2" "$card\BASLUS-21041-SH2" }
Copy-Item $all[$i].FullName "$card\BASLUS-21041-SH2\SH2-003" -Force
& py -3.11 -I "$A\mkpad.py" ($seed*100+$i) 240 "$A\$name.pad.txt" $(if ($roam) { "roam" })
$t0=Get-Date
$o = & "$W\claude-padscript\bench.ps1" -secs 0 -exe $exe -launcher $launcher -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_GS_PARSTATS=1;PS2X_VU1_KEY_SAMPLE=;PS2X_VU1_AOT_DUMP=$A\untr-$name.bin;PS2X_GSDUMP=$A\cap-$name.bin;PS2X_VULKAN_MC_ROOT=$card;PS2X_PAD_SCRIPT=$A\$name.pad.txt;$extra"
$m=[regex]::Match("$o",'started pid (\d+)'); if (-not $m.Success) { "did not start: $o"; exit 1 }
$id=[int]$m.Groups[1].Value
foreach ($s in $at) {
  while (((Get-Date)-$t0).TotalSeconds -lt $s) { Start-Sleep 1; if (-not (Get-Process -Id $id -ErrorAction SilentlyContinue)) { 'ENDED'; exit 1 } }
  & "$A\f9.ps1" -procId $id; Start-Sleep 2; & "$W\claude-padscript\shot.ps1" -procId $id -out "$A\$name-$s.png" | Out-Null
}
while (((Get-Date)-$t0).TotalSeconds -lt $secs) { Start-Sleep 1 }
Stop-Process -Id $id -Force; Start-Sleep 1; Copy-Item "$G\bench\run.log" "$A\$name.run.log" -Force
Select-String "$A\$name.run.log" -Pattern 'gsdump|capture' | Select-Object -First 12 -ExpandProperty Line
Get-ChildItem "$A\cap-$name*" | Select-Object Name,Length
