# Runs a check against the real UE editor: starts the editor without a window
# on a test level, waits for its session, then runs a script from
# maya/liveUnrealViewport/tests/gui/ in interactive Maya.
#   tools/run-e2e-check.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore] [-Config Release]
#                           [-Script alignment_check.py] [-Level /Game/LuvTests/L_AxisTest]
#                           [-UeArgs '-ExecCmds="r.AntiAliasingMethod 0"'] [-Tag name]
# -UseModule loads the plugin from the Maya module in dist/maya instead of the build tree.
# -Windowed starts the editor with its windows on screen (checks that click UE's own windows).
# -UeArgs adds arguments to the editor's command line; -Tag is appended to the
# output folder name.
# Results go to build/e2e-check/<device>/ for alignment_check.py, otherwise to
# build/e2e-check/<script name>-<device>/. Analyze the alignment check with
#   python maya/liveUnrealViewport/tests/gui/analyze_alignment.py build/e2e-check/<device>
# (run it with -UeArgs '-ExecCmds="r.AntiAliasingMethod 0"', see alignment_check.py)
# and the deformed-character check (-Script deform_check.py -Level /Game/LuvTests/L_MeshTest) with
#   python maya/liveUnrealViewport/tests/gui/analyze_deform.py build/e2e-check/deform_check-<device>
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$Script = 'alignment_check.py',
  [string]$Level = '/Game/LuvTests/L_AxisTest',
  [string]$Config = 'Release',
  [string]$MayaLocation = '',  # Maya 2022, 2024 or 2026 (the default); see tools/maya-version.ps1
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4',
  [string]$UeArgs = '',
  [string]$Tag = '',
  # Load the plugin from the Maya module in dist/maya (tools/package.ps1 or
  # cmake --install) instead of the build tree.
  [switch]$UseModule,
  [switch]$Windowed
)
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config $Config
. (Join-Path $PSScriptRoot 'maya-sandbox.ps1')  # Maya with its own preferences folder
$prefsBefore = $null; $prefsOk = $true
$name = [IO.Path]::GetFileNameWithoutExtension($Script)
$out = if ($name -eq 'alignment_check') { Join-Path $repo "build\e2e-check\$Device" } else { Join-Path $repo "build\e2e-check\$name-$Device" }
if ($mayaTarget.Version -ne $LuvDefaultMayaVersion) { $out = "$out-maya$($mayaTarget.Version)" }
if ($Tag) { $out = "$out-$Tag" }
New-Item -ItemType Directory -Force $out | Out-Null
Get-ChildItem $out -Recurse -File | Remove-Item

$uproject = Join-Path $repo 'ue\LiveUnrealViewportHost\LiveUnrealViewportHost.uproject'
$ueLog = Join-Path $out 'ue.log'
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
  -ArgumentList (@("`"$uproject`"", $Level) + $(if ($Windowed) { @() } else { @('-RenderOffscreen') }) + @('-unattended', '-nosplash', "-abslog=`"$ueLog`"") + $(if ($UeArgs) { @($UeArgs) } else { @() })) `
  -PassThru -WindowStyle Hidden
try {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }

  if ($UseModule) {
    $env:MAYA_MODULE_PATH = Join-Path $repo 'dist\maya'
    $env:LUV_PLUGIN_PATH = 'liveUnrealViewport'  # found through the module
  } else {
    Remove-Item Env:MAYA_MODULE_PATH -ErrorAction SilentlyContinue
    $env:LUV_PLUGIN_PATH = $mayaTarget.Plugin
  }
  $env:LUV_GUI_OUT = $out
  $env:LUV_EDITOR_PID = "$($ue.Id)"  # other editors may be running
  $env:LUV_GUI_SCRIPT = Join-Path $repo "maya\liveUnrealViewport\tests\gui\$Script"
  Remove-Item Env:LUV_IPC_SUFFIX -ErrorAction SilentlyContinue
  $env:MAYA_VP2_DEVICE_OVERRIDE = $Device
  $env:MAYA_NO_HOME = '1'
  $env:MAYA_DISABLE_CIP = '1'
  $env:MAYA_DISABLE_CER = '1'
  $env:MAYA_DISABLE_ADP = '1'
  $prefsBefore = Enter-MayaSandbox -Root $out -PluginPath $env:LUV_PLUGIN_PATH -MayaVersion $mayaTarget.Version
  $mel = Join-Path $repo 'maya\liveUnrealViewport\tests\gui\run_gui_script.mel'
  $maya = Start-Process -FilePath (Join-Path $mayaTarget.Location 'bin\maya.exe') -ArgumentList @('-script', "`"$mel`"", '-log', "`"$(Join-Path $out 'maya.log')`"") -PassThru
  if (-not $maya.WaitForExit(600000)) { Stop-Process -Id $maya.Id -Force; Write-Output 'Maya did not finish within 10 minutes' }
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
  if ($null -ne $prefsBefore) { $prefsOk = Exit-MayaSandbox $prefsBefore }
}
$resultFile = Join-Path $out 'result.json'
if (Test-Path $resultFile) { Get-Content $resultFile -TotalCount 12 } else { Write-Output 'no result.json' }
if (-not $prefsOk) { exit 1 }
