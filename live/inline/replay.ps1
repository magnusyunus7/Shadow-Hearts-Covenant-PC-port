# replay.ps1 -exe <name in game folder> -out <dir>: runs the Fusion RAM replay (PS2X_SHC_FUSION_REPLAY)
# of every captures\fusion-*.ram (or -pattern) with that exe and keeps each run's [fusion:*] lines in
# <dir>\<capture>.txt. Used to compare two builds' game code (claude-inline: same objects except the
# inlined game units; the heaphint runtime adds a whole-RAM hash to every replay frame).
param([string]$exe, [string]$out, [int]$timeout = 180, [string]$pattern = 'fusion-*.ram')
$game = Join-Path $PSScriptRoot '..\vulkan-prototype\game' | Resolve-Path
New-Item -ItemType Directory -Force $out | Out-Null
foreach ($cap in Get-ChildItem (Join-Path $game "captures\$pattern") | Sort-Object Name) {
    $log = Join-Path $out ($cap.BaseName + '.log')
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = Join-Path $game $exe
    $psi.Arguments = 'C:\shc\extracted\disc1\SLUS_210.41'
    $psi.WorkingDirectory = 'C:\shc\port'
    $psi.UseShellExecute = $false
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $psi.EnvironmentVariables['PS2X_SHC_FUSION_REPLAY'] = $cap.FullName
    $p = [System.Diagnostics.Process]::Start($psi)
    $errTask = $p.StandardError.ReadToEndAsync()
    $outTask = $p.StandardOutput.ReadToEndAsync()
    if (-not $p.WaitForExit($timeout * 1000)) { $p.Kill(); $note = 'TIMEOUT' } else { $note = "exit $($p.ExitCode)" }
    $text = $errTask.Result + $outTask.Result
    Set-Content -Path $log -Value $text -Encoding utf8
    $lines = ($text -split "`n") | Where-Object { $_ -match '^\[fusion:' -or $_ -match 'Fusion|replay' }
    Set-Content -Path (Join-Path $out ($cap.BaseName + '.txt')) -Value (@($note) + $lines) -Encoding utf8
    "{0}: {1}, {2} lines" -f $cap.Name, $note, $lines.Count
}
