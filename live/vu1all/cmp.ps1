param([int]$cases = 60, [int]$seed = 1, [string]$in = 'new.bin', [string]$exe = 'scan.exe')
# cmp.ps1: scan.exe on the interpreter and on the translations, same inputs, compared case by case.
$W = Split-Path $PSScriptRoot -Parent; Set-Location $PSScriptRoot; $env:PATH += ";$W\claude-vu1reg"
$caps = @(Get-ChildItem "$W\vulkan-prototype\game\vu1-captures\*.bin" | ForEach-Object FullName) + @("$W\vulkan-prototype\game\domremy-vu1.bin","$W\vulkan-prototype\game\battle-vu1.bin","C:\shc\research\vu1-sky-pan.bin","C:\shc\research\vu1-collapse.bin")
$env:PS2X_VU1_AOT = $null; & ".\$exe" $in $cases $seed @caps > on.txt 2> on.err; $r1 = $LASTEXITCODE
$env:PS2X_VU1_AOT = '0'; & ".\$exe" $in $cases $seed @caps > off.txt 2> off.err; $r2 = $LASTEXITCODE; $env:PS2X_VU1_AOT = $null
$x = @(Get-Content on.txt); $y = @(Get-Content off.txt); $bad = @(for ($i = 0; $i -lt [Math]::Max($x.Count, $y.Count); ++$i) { if ($x[$i] -ne $y[$i]) { "$($x[$i])  |  $($y[$i])" } })
"exit $r1/$r2, cases $($x.Count)/$($y.Count), differing $($bad.Count)"; $bad | Select-Object -First 10
