# Runs a GUI check script in interactive Maya against fake-ue.
#   tools/run-maya-gui-check.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore] [-Config Release] [-NoColorManagement]
#                                [-Script composite_check.py] [-FakeUeArgs '--time-color --delay-ms 30'] [-Tag name]
#                                [-MayaLocation 'C:\Program Files\Autodesk\Maya2024']
# -Script names a file in maya/liveUnrealViewport/tests/gui (default: the compositing check).
# -MayaLocation picks the Maya (2022, 2024 or 2026, default 2026) and the plug-in build for it
# (tools/maya-version.ps1); results of another version than 2026 get a -maya<version> suffix.
# -FakeUeArgs adds options to fake-ue; -Tag is appended to the output folder name, so runs with
# different options keep their results apart.
# Opens a Maya window for a short time. Results go to build/gui-check/<device>[-raw]/ for the
# compositing check and to build/gui-check/<script name>-<device>/ for other scripts.
# Maya runs with its own preferences folder (tools/maya-sandbox.ps1); the run fails when the
# user's Maya preferences changed.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$Config = 'Release',
  [string]$MayaLocation = '',
  [switch]$NoColorManagement,
  [string]$Script = 'composite_check.py',
  [string]$FakeUeArgs = '',
  [string]$Tag = ''
)
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-sandbox.ps1')
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config $Config
if ($mayaTarget.Version -ne $LuvDefaultMayaVersion) { $Tag = (@("maya$($mayaTarget.Version)", $Tag) | Where-Object { $_ }) -join '-' }
$prefix = if ($Script -eq 'composite_check.py') { '' } else { [IO.Path]::GetFileNameWithoutExtension($Script) + '-' }
$out = Join-Path $repo ("build\gui-check\$prefix$Device" + $(if ($NoColorManagement) { '-raw' } else { '' }) + $(if ($Tag) { "-$Tag" } else { '' }))
New-Item -ItemType Directory -Force $out | Out-Null
Get-ChildItem $out -File | Remove-Item

$env:LUV_PLUGIN_PATH = $mayaTarget.Plugin
if (-not (Test-Path $env:LUV_PLUGIN_PATH)) { Write-Error "missing $($env:LUV_PLUGIN_PATH) (build the plug-in for Maya $($mayaTarget.Version) first)"; exit 2 }
$env:LUV_GUI_OUT = $out
$env:LUV_GUI_SCRIPT = Join-Path $repo "maya\liveUnrealViewport\tests\gui\$Script"
$env:LUV_IPC_SUFFIX = 'GuiCheck' + [guid]::NewGuid().ToString('N').Substring(0, 8)
$env:MAYA_VP2_DEVICE_OVERRIDE = $Device
$env:LUV_GUI_COLOR_MANAGEMENT = $(if ($NoColorManagement) { '0' } else { '1' })
# Skip the Home screen and other start-up prompts so the check runs unattended.
$env:MAYA_NO_HOME = '1'
$env:MAYA_DISABLE_CIP = '1'
$env:MAYA_DISABLE_CER = '1'
$env:MAYA_DISABLE_ADP = '1'

$prefsBefore = Enter-MayaSandbox -Root $out -PluginPath $env:LUV_PLUGIN_PATH -MayaVersion $mayaTarget.Version
$fakeUe = Start-Process -FilePath (Join-Path $repo "build\shared\tools\$Config\fake-ue.exe") `
  -ArgumentList (@('--suffix', $env:LUV_IPC_SUFFIX) + ($FakeUeArgs -split '\s+' | Where-Object { $_ })) -PassThru -WindowStyle Hidden `
  -RedirectStandardOutput (Join-Path $out 'fake-ue.log') -RedirectStandardError (Join-Path $out 'fake-ue.err')
try {
  $mel = Join-Path $repo 'maya\liveUnrealViewport\tests\gui\run_gui_script.mel'
  $mayaProcess = Start-Process -FilePath (Join-Path $mayaTarget.Location 'bin\maya.exe') -ArgumentList @('-script', "`"$mel`"", '-log', "`"$(Join-Path $out 'maya.log')`"") -PassThru
  if (-not $mayaProcess.WaitForExit(900000)) { Stop-Process -Id $mayaProcess.Id -Force; Write-Output 'Maya did not finish within 15 minutes' }
}
finally {
  Stop-Process -Id $fakeUe.Id -Force -ErrorAction SilentlyContinue
  $prefsOk = Exit-MayaSandbox $prefsBefore
}
$resultFile = Join-Path $out 'result.json'
if (Test-Path $resultFile) { Get-Content $resultFile } else { Write-Output 'no result.json' }
if (-not $prefsOk) { exit 1 }
