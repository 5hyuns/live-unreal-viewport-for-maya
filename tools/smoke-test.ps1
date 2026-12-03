# Smoke test of the package in dist/ (tools/package.ps1): makes a blank UE
# project with only the packaged plugin, opens it without a window on a level
# without geometry, starts Maya with the plug-in found through the module in dist/maya
# only, and runs tests/gui/smoke_check.py (menu, connect, UE image, a deforming
# character, a 10-frame playblast), scored by tests/gui/analyze_smoke.py.
#   tools/smoke-test.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore]
# Results in build/smoke-test/<device>/. Exit code 0 on a pass.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$MayaLocation = '',  # Maya 2022, 2024 or 2026 (the default); see tools/maya-version.ps1
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config 'Release'
. (Join-Path $PSScriptRoot 'maya-sandbox.ps1')  # Maya with its own preferences folder
$prefsBefore = $null; $prefsOk = $true
$dist = Join-Path $repo 'dist'
$package = Join-Path $dist 'ue\LiveUnrealViewport'
if (-not (Test-Path (Join-Path $package 'LiveUnrealViewport.uplugin'))) { throw "no package in $dist (run tools/package.ps1)" }
$root = Join-Path $repo "build\smoke-test\$Device"
$proj = Join-Path $root 'LuvBlank'
$out = Join-Path $root 'out'
$gui = Join-Path $repo 'maya\liveUnrealViewport\tests\gui'

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $proj 'Plugins'), $out | Out-Null
Set-Content (Join-Path $proj 'LuvBlank.uproject') '{ "FileVersion": 3, "EngineAssociation": "5.4", "Plugins": [ { "Name": "LiveUnrealViewport", "Enabled": true } ] }'
Copy-Item -Recurse $package (Join-Path $proj 'Plugins\LiveUnrealViewport')
# The level of the streamed-mesh checks: only sun, sky and exposure, so every
# finite depth pixel belongs to a mesh streamed from Maya.
New-Item -ItemType Directory -Force (Join-Path $proj 'Content\LuvTests') | Out-Null
Copy-Item (Join-Path $repo 'ue\LiveUnrealViewportHost\Content\LuvTests\L_MeshTest.umap') (Join-Path $proj 'Content\LuvTests')

# Anti-aliasing off: temporal anti-aliasing moves the edges of moving objects.
$ueLog = Join-Path $root 'ue.log'
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
  -ArgumentList @("`"$(Join-Path $proj 'LuvBlank.uproject')`"", '/Game/LuvTests/L_MeshTest', '-RenderOffscreen', '-unattended',
    '-nosplash', '-ExecCmds="r.AntiAliasingMethod 0"', "-abslog=`"$ueLog`"") `
  -PassThru -WindowStyle Hidden
try {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }

  $env:MAYA_MODULE_PATH = Join-Path $dist 'maya'
  $env:LUV_PLUGIN_PATH = 'liveUnrealViewport'  # found through the module
  $env:PYTHONDONTWRITEBYTECODE = '1'  # leaves dist/ as packaged
  $env:LUV_GUI_OUT = $out
  $env:LUV_EDITOR_PID = "$($ue.Id)"  # other editors may be running
  $env:LUV_GUI_SCRIPT = Join-Path $gui 'smoke_check.py'
  Remove-Item Env:LUV_IPC_SUFFIX -ErrorAction SilentlyContinue
  $env:MAYA_VP2_DEVICE_OVERRIDE = $Device
  $env:MAYA_NO_HOME = '1'
  $env:MAYA_DISABLE_CIP = '1'
  $env:MAYA_DISABLE_CER = '1'
  $env:MAYA_DISABLE_ADP = '1'
  $prefsBefore = Enter-MayaSandbox -Root $out -PluginPath $env:LUV_PLUGIN_PATH -MayaVersion $mayaTarget.Version
  $mel = Join-Path $gui 'run_gui_script.mel'
  $maya = Start-Process -FilePath (Join-Path $mayaTarget.Location 'bin\maya.exe') `
    -ArgumentList @('-script', "`"$mel`"", '-log', "`"$(Join-Path $root 'maya.log')`"") -PassThru
  if (-not $maya.WaitForExit(600000)) { Stop-Process -Id $maya.Id -Force; 'Maya did not finish within 10 minutes' }
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
  if ($null -ne $prefsBefore) { $prefsOk = Exit-MayaSandbox $prefsBefore }
}
if (-not (Test-Path (Join-Path $out 'result.json'))) { throw "no result.json in $out (see $root\maya.log)" }
Push-Location $gui
try { python analyze_smoke.py $out $dist; $code = $LASTEXITCODE } finally { Pop-Location }
if (-not $prefsOk -and $code -eq 0) { $code = 1 }
exit $code
