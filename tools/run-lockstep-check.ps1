# Checks the UE lockstep playblast state against the real editor (no Maya):
# starts the editor without a window on a test level, then runs fake-maya
#   1  interactive, 30 frames             (no playblast state)
#   2  playblast, 100 frames, render warm-up 4, engine warm-up 3
#   3  playblast, 100 frames, render warm-up 0, engine warm-up 0
#   4  playblast, 6 frames 3 s apart (a heavy Maya scene)
# and reads the editor log: each playblast must stay one playblast state with
# all its frames, exactly frames - 1 + engine warm-up world ticks between its
# first and last frame, and the time step restored to the editor's own
# (fixed off).
#   tools/run-lockstep-check.ps1 [-Level /Game/LuvTests/L_AxisTest]
# Results go to build/lockstep-check/ (ue.log, fake-maya-<run>.log, result.txt).
param(
  [string]$Level = '/Game/LuvTests/L_AxisTest',
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$repo = Split-Path -Parent $PSScriptRoot
$out = Join-Path $repo 'build\lockstep-check'
New-Item -ItemType Directory -Force $out | Out-Null
Get-ChildItem $out -File | Remove-Item
$fakeMaya = Join-Path $repo 'build\shared\tools\Release\fake-maya.exe'
$uproject = Join-Path $repo 'ue\LiveUnrealViewportHost\LiveUnrealViewportHost.uproject'
$ueLog = Join-Path $out 'ue.log'

$runs = @(
  @{ Name = 'interactive'; Args = @('--mode', 'interactive', '--frames', '30') },
  @{ Name = 'playblast-warm'; Args = @('--playblast', '--frames', '100', '--warmup', '4', '--engine-warmup', '3'); Engine = 3 },
  @{ Name = 'playblast-cold'; Args = @('--playblast', '--frames', '100', '--warmup', '0', '--engine-warmup', '0'); Engine = 0 },
  @{ Name = 'playblast-slow'; Args = @('--playblast', '--frames', '6', '--warmup', '0', '--engine-warmup', '0', '--frame-gap-ms', '3000'); Engine = 0; Frames = 6 }
)
$lines = @()
$ok = $true
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
  -ArgumentList @("`"$uproject`"", $Level, '-RenderOffscreen', '-unattended', '-nosplash', "-abslog=`"$ueLog`"") `
  -PassThru -WindowStyle Hidden
try {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }
  Start-Sleep -Seconds 5  # let the level finish loading its shaders
  foreach ($run in $runs) {
    $log = Join-Path $out "fake-maya-$($run.Name).log"
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $fakeMaya -ArgumentList ($run.Args + @('--no-stamps', '--static-camera', '--width', '1280', '--height', '720', '--connect-timeout-ms', '30000')) `
      -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $p.WaitForExit()
    $watch.Stop()
    $lines += "{0}: exit {1}, {2:N1} s" -f $run.Name, $p.ExitCode, $watch.Elapsed.TotalSeconds
    if ($p.ExitCode -ne 0) { $ok = $false }
    Start-Sleep -Seconds 3  # the editor notices the disconnect
  }
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
}

$started = @(Select-String -Path $ueLog -Pattern 'Playblast started')
$ended = @(Select-String -Path $ueLog -Pattern 'Playblast ended \((.+)\): (\d+) frames, (\d+) world ticks between the first and the last, (\d+) in all; time step restored \(fixed (\w+)')
$playblasts = @($runs | Where-Object { $_.Name -like 'playblast*' })
$lines += "playblast states entered: $($started.Count), left: $($ended.Count) (expected $($playblasts.Count) and $($playblasts.Count))"
if ($started.Count -ne $playblasts.Count -or $ended.Count -ne $playblasts.Count) { $ok = $false }
for ($i = 0; $i -lt [Math]::Min($ended.Count, $playblasts.Count); $i++) {
  $g = $ended[$i].Matches[0].Groups
  $frames = [int]$g[2].Value; $between = [int]$g[3].Value; $fixed = $g[5].Value
  $count = if ($playblasts[$i].Frames) { $playblasts[$i].Frames } else { 100 }
  $want = $count - 1 + $playblasts[$i].Engine
  $good = $frames -eq $count -and $between -eq $want -and $fixed -eq 'off'
  $lines += "{0}: left on '{1}', {2} frames, {3} world ticks between first and last (want {4}), {5} in all, fixed step after: {6}  {7}" -f `
    $playblasts[$i].Name, $g[1].Value, $frames, $between, $want, $g[4].Value, $fixed, $(if ($good) { 'ok' } else { 'FAIL' })
  if (-not $good) { $ok = $false }
}
$lines += "lockstep " + $(if ($ok) { 'PASS' } else { 'FAIL' })
$lines | Set-Content (Join-Path $out 'result.txt')
$lines
