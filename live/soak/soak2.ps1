# soak.ps1 -secs N -saves a,b,.. -tag T [-exe ..] [-launcher ..] [-extra ..] : one run per save (index into the list of
# every save on the user's two cards), random pad input, on a COPY of the card; samples memory every 10 s.
param([int]$secs=240,[int[]]$saves,[string]$tag='s',[string]$exe='ps2EntryRunner.vulkan-printfix.exe',[string]$launcher='run-printfix-test.cmd',[string]$extra='',[int]$seed=1,[switch]$roam,[string]$setmap='')
$W=(Resolve-Path "$PSScriptRoot\..").Path; $G="$W\vulkan-prototype\game"; $A=$PSScriptRoot
Add-Type -AssemblyName System.Drawing
$all = @(Get-ChildItem "$G\test-card\mc0\BASLUS-21041-SH2\SH2-0*") + @(Get-ChildItem "$G\test-card\mc1\BASLUS-21041-SH2\SH2-0*")
$prev=@()
foreach ($i in $saves) {
  for ($k=0; $k -lt 24 -and (Get-Process ps2Entry* -ErrorAction SilentlyContinue | Where-Object { $prev -contains $_.Id }); $k++) { Start-Sleep 5 }  # our last game still closing
  $running=@(Get-Process ps2Entry* -ErrorAction SilentlyContinue); if ($running.Count) { 'GAME RUNNING, stopping: ' + (($running | ForEach-Object { "$($_.Name) pid $($_.Id) since $($_.StartTime.ToString('HH:mm:ss'))" }) -join ', '); exit 1 }
  if (Get-Process cs2 -ErrorAction SilentlyContinue) { 'USER IS PLAYING cs2, stopping'; exit 1 }
  $name="$tag-$i"; $card="$A\card-$name\mc0"; New-Item -ItemType Directory -Force $card | Out-Null
  if (-not (Test-Path "$card\BASLUS-21041-SH2")) { Copy-Item -Recurse "$G\bench\card-1211\mc0\BASLUS-21041-SH2" "$card\BASLUS-21041-SH2" }
  Copy-Item $all[$i].FullName "$card\BASLUS-21041-SH2\SH2-003" -Force
  if ($setmap) { & py -3.11 -I "$A\setmap.py" "$card\BASLUS-21041-SH2\SH2-003" $setmap }  # start in another area
  & py -3.11 -I "$A\mkpad.py" ($seed*100+$i) ($secs) "$A\$name.pad.txt" $(if ($roam) { "roam" })
  $t0=Get-Date
  $o = & "$W\claude-padscript\bench.ps1" -secs 0 -exe $exe -launcher $launcher -extra "PS2X_EE_TIMER_REALTIME=0;PS2X_GS_PARSTATS=1;PS2X_VU1_KEY_SAMPLE=;PS2X_VU1_AOT_DUMP=$A\untr-$name.bin;PS2X_GSDUMP=$A\cap-$name.bin;PS2X_VULKAN_MC_ROOT=$card;PS2X_PAD_SCRIPT=$A\$name.pad.txt$(if ($extra) { ";$extra" })"
  $m=[regex]::Match("$o",'started pid (\d+)'); if (-not $m.Success) { "$name did not start: $o"; continue }
  $id=[int]$m.Groups[1].Value; $prev=@($id); $mem=@(); $ended=$false; $shot=0
  while (((Get-Date)-$t0).TotalSeconds -lt $secs) {
    Start-Sleep 10
    $p=Get-Process -Id $id -ErrorAction SilentlyContinue
    if (-not $p) { $ended=$true; break }
    $other=@(Get-Process ps2Entry*,cs2 -ErrorAction SilentlyContinue | Where-Object Id -ne $id); if ($other.Count) { Stop-Process -Id $id -Force; "$name STOPPED: user started $($other[0].Name)"; exit 1 }
    $mem += [pscustomobject]@{t=[int]((Get-Date)-$t0).TotalSeconds; mb=[int]($p.PrivateMemorySize64/1MB); h=$p.HandleCount; th=$p.Threads.Count}
    $e=((Get-Date)-$t0).TotalSeconds
    if (($shot -eq 0 -and $e -gt 85) -or ($shot -eq 1 -and $e -gt $secs/2+30) -or ($shot -eq 2 -and $e -gt $secs-25)) { $shot++; if ($shot -eq 1) { & "$A\f1.ps1" -procId $id; Start-Sleep 1 }; & "$W\claude-padscript\shot.ps1" -procId $id -out "$A\$name-$shot.png" | Out-Null }
  }
  if (-not $ended) { Stop-Process -Id $id -Force }
  Wait-Process -Id $id -Timeout 30 -ErrorAction SilentlyContinue  # gone before the next run looks for other games
  Start-Sleep 2
  Copy-Item "$G\bench\run.log" "$A\$name.run.log" -Force; $mem | Export-Csv "$A\$name.mem.csv" -NoTypeInformation
  $log="$A\$name.run.log"
  $r=@(Select-String $log -Pattern 'guest_vblank_per_s=([\d.]+)' | ForEach-Object { [double]$_.Matches[0].Groups[1].Value })
  $err=@(Select-String $log -Pattern 'backend call failed|missing-target|mismatch|abort|exception|draw failed|access violation|unimplemented|device lost')
  $un=(Select-String $log -Pattern 'underruns (\d+)' | Select-Object -Last 1).Matches[0].Groups[1].Value
  $mm=@($mem | Where-Object t -gt 90); "{0} ({1} {2}): {3}mean {4:N1} min {5:N1} errors {6} underruns {7} mem {8}->{9} MB max {10} handles {11}->{12}" -f $name, $all[$i].Directory.Parent.Name, $all[$i].Name, $(if($ended){'*** PROCESS ENDED *** '}else{''}), ($r|Measure-Object -Average).Average, ($r|Measure-Object -Minimum).Minimum, $err.Count, $un, $mm[0].mb, $mm[-1].mb, ($mm|Measure-Object mb -Maximum).Maximum, $mm[0].h, $mm[-1].h
  if ($err.Count) { $err | Select-Object -First 3 -ExpandProperty Line }
}
