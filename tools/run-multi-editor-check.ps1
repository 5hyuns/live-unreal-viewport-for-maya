# Two UE editors at once: opens the host project and a second project
# (LuvSecond, a content-only copy with the host's built plugin) without
# windows, then runs tests/gui/editors_check.py in interactive Maya, which
# lists both, connects to one by project name and switches to the other by
# process id.
#   tools/run-multi-editor-check.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore] [-Config Release]
# Results in build/multi-editor-check/<device>/. Exit code 0 on a pass.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$Config = 'Release',
  [string]$MayaLocation = '',  # Maya 2022, 2024 or 2026 (the default); see tools/maya-version.ps1
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config $Config
. (Join-Path $PSScriptRoot 'maya-sandbox.ps1')  # Maya with its own preferences folder
$prefsBefore = $null; $prefsOk = $true
$host_ = Join-Path $repo 'ue\LiveUnrealViewportHost'
$root = Join-Path $repo "build\multi-editor-check\$Device"
$second = Join-Path $root 'LuvSecond'
$out = Join-Path $root 'out'
$gui = Join-Path $repo 'maya\liveUnrealViewport\tests\gui'

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force (Join-Path $second 'Plugins\LiveUnrealViewport'), (Join-Path $second 'Content\LuvTests'), $out | Out-Null
Set-Content (Join-Path $second 'LuvSecond.uproject') '{ "FileVersion": 3, "EngineAssociation": "5.4", "Plugins": [ { "Name": "LiveUnrealViewport", "Enabled": true } ] }'
$plugin = Join-Path $host_ 'Plugins\LiveUnrealViewport'
Get-ChildItem $plugin | Where-Object { $_.Name -notin @('Intermediate', 'Source') } |
  Copy-Item -Destination (Join-Path $second 'Plugins\LiveUnrealViewport') -Recurse
Copy-Item (Join-Path $host_ 'Content\LuvTests\L_MeshTest.umap') (Join-Path $second 'Content\LuvTests')

function Start-Editor([string]$uproject, [string]$log) {
  Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
    -ArgumentList @("`"$uproject`"", '/Game/LuvTests/L_MeshTest', '-RenderOffscreen', '-unattended', '-nosplash', "-abslog=`"$log`"") `
    -PassThru -WindowStyle Hidden
}
function Wait-Session($proc, [string]$log) {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $log) -and (Select-String -Path $log -Pattern 'Session ready' -Quiet))) {
    if ($proc.HasExited) { throw "UE exited before its session was ready (see $log)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $log)" }
    Start-Sleep -Seconds 2
  }
}

$hostLog = Join-Path $root 'ue-host.log'
$secondLog = Join-Path $root 'ue-second.log'
$ueHost = Start-Editor (Join-Path $host_ 'LiveUnrealViewportHost.uproject') $hostLog
$ueSecond = Start-Editor (Join-Path $second 'LuvSecond.uproject') $secondLog
try {
  Wait-Session $ueHost $hostLog
  Wait-Session $ueSecond $secondLog

  Remove-Item Env:MAYA_MODULE_PATH -ErrorAction SilentlyContinue
  $env:LUV_PLUGIN_PATH = $mayaTarget.Plugin
  $env:LUV_GUI_OUT = $out
  $env:LUV_GUI_SCRIPT = Join-Path $gui 'editors_check.py'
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
  Stop-Process -Id $ueHost.Id, $ueSecond.Id -Force -ErrorAction SilentlyContinue
  if ($null -ne $prefsBefore) { $prefsOk = Exit-MayaSandbox $prefsBefore }
}

$resultFile = Join-Path $out 'result.json'
if (-not (Test-Path $resultFile)) { throw "no result.json in $out (see $root\maya.log)" }
$result = Get-Content $resultFile -Raw | ConvertFrom-Json
$fail = 0
foreach ($p in $result.checks.PSObject.Properties) {
  "{0,-5} {1}" -f $(if ($p.Value) { 'PASS' } else { $fail++; 'FAIL' }), $p.Name
}
# Each editor saw Maya come (the second one also saw it leave).
$logChecks = [ordered]@{
  'second editor saw Maya connect' = (Select-String -Path $secondLog -Pattern 'Maya [0-9.]+ connected \(pid' -Quiet)
  'second editor saw Maya leave'   = (Select-String -Path $secondLog -Pattern 'Maya [0-9.]+ disconnected \(pid' -Quiet)
  'host editor saw Maya connect'   = (Select-String -Path $hostLog -Pattern 'Maya [0-9.]+ connected \(pid' -Quiet)
}
foreach ($k in $logChecks.Keys) { "{0,-5} {1}" -f $(if ($logChecks[$k]) { 'PASS' } else { $fail++; 'FAIL' }), $k }
if ($result.error) { "error: $($result.error)"; $fail++ }
if (-not $prefsOk) { $fail++ }
if ($fail) { "$fail FAILED"; exit 1 }
'ALL PASS'
exit 0
