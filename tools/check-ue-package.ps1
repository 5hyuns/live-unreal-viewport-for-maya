# Checks the packaged UE plugin (dist/ue/LiveUnrealViewport) in a new blank
# project: makes build/ue-package-check/LuvBlank with only that plugin, opens it
# without a window, and lets fake-maya stream meshes and save the frames.
#   tools/check-ue-package.ps1 [-UnrealLocation 'C:\Program Files\Epic Games\UE_5.4'] [-Frames 20]
# Passes when the session starts and fake-maya gets every frame.
param(
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4',
  [int]$Frames = 20
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$package = Join-Path $repo 'dist\ue\LiveUnrealViewport'
$root = Join-Path $repo 'build\ue-package-check'
$proj = Join-Path $root 'LuvBlank'
if (-not (Test-Path (Join-Path $package 'LiveUnrealViewport.uplugin'))) { throw "no package in $package (run tools/package-ue.ps1)" }

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $proj 'Plugins') | Out-Null
Set-Content (Join-Path $proj 'LuvBlank.uproject') '{ "FileVersion": 3, "EngineAssociation": "5.4", "Plugins": [ { "Name": "LiveUnrealViewport", "Enabled": true } ] }'
Copy-Item -Recurse $package (Join-Path $proj 'Plugins\LiveUnrealViewport')

$ueLog = Join-Path $root 'ue.log'
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
  -ArgumentList @("`"$(Join-Path $proj 'LuvBlank.uproject')`"", '-RenderOffscreen', '-unattended', '-nosplash', "-abslog=`"$ueLog`"") `
  -PassThru -WindowStyle Hidden
$ok = $false
try {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }
  $frameDir = Join-Path $root 'frames'
  & (Join-Path $repo 'build\shared\tools\Release\fake-maya.exe') --frames $Frames --meshes --no-stamps --out $frameDir *> (Join-Path $root 'fake-maya.log')
  $saved = @(Get-ChildItem $frameDir -Filter 'color_*.png' -ErrorAction SilentlyContinue).Count
  "fake-maya exit $LASTEXITCODE, frames saved $saved of $Frames"
  $ok = $LASTEXITCODE -eq 0 -and $saved -eq $Frames
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
}
if ($ok) { 'RESULT PASS' } else { 'RESULT FAIL'; exit 1 }
