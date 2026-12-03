# UE frame rate and image while the UE editor window is minimized, as when
# the user works in Maya: opens a blank project in the windowed editor (not
# -unattended, which never throttles) on a level with sky and clouds,
# minimizes the editor's main window, then runs tests/gui/background_check.py
# in Maya with its own preferences folder.
#   tools/run-background-check.ps1 [-Level /Engine/Maps/Templates/OpenWorld] [-BuiltPlugin] [-NoMinimize] [-Tag name]
#     [-Script settle_check.py]  (default background_check.py) [-UeArgs '<more editor arguments>']
# Without -BuiltPlugin the project uses the plugin installed in the engine;
# with it, a copy of the host project's built plugin (it wins over the
# engine's). Results in build/background-check/<tag>/.
param(
  [string]$Level = '/Engine/Maps/Templates/OpenWorld',
  [switch]$BuiltPlugin,
  [switch]$NoMinimize,
  [string]$Tag = 'run',
  [string]$Script = 'background_check.py',
  [string]$Device = 'VirtualDeviceDx11',
  [string]$UeArgs = '',
  [string]$MayaLocation = '',  # Maya 2022, 2024 or 2026 (the default); see tools/maya-version.ps1
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config 'Release'
. (Join-Path $PSScriptRoot 'maya-sandbox.ps1')  # Maya with its own preferences folder
$prefsBefore = $null; $prefsOk = $true
$root = Join-Path $repo "build\background-check\$Tag"
$proj = Join-Path $root 'LuvBackground'
$out = Join-Path $root 'out'
$gui = Join-Path $repo 'maya\liveUnrealViewport\tests\gui'
Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $proj, $out | Out-Null
Set-Content (Join-Path $proj 'LuvBackground.uproject') '{ "FileVersion": 3, "EngineAssociation": "5.4" }'
if ($BuiltPlugin) {
  $dest = Join-Path $proj 'Plugins\LiveUnrealViewport'
  New-Item -ItemType Directory -Force $dest | Out-Null
  Get-ChildItem (Join-Path $repo 'ue\LiveUnrealViewportHost\Plugins\LiveUnrealViewport') |
    Where-Object { $_.Name -notin @('Intermediate', 'Source') } | Copy-Item -Destination $dest -Recurse
}

Add-Type -Namespace Luv -Name Win -MemberDefinition '[DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int cmd);'
$ueLog = Join-Path $root 'ue.log'
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor.exe') `
  -ArgumentList (@("`"$(Join-Path $proj 'LuvBackground.uproject')`"", $Level, '-nosplash', "-abslog=`"$ueLog`"") + @($UeArgs | Where-Object { $_ })) -PassThru
try {
  $deadline = (Get-Date).AddMinutes(15)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 15 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }
  Start-Sleep -Seconds 20  # level and editor windows
  $ue.Refresh()
  if (-not $NoMinimize) {
    if ($ue.MainWindowHandle -eq [IntPtr]::Zero) { throw 'no editor main window to minimize' }
    [Luv.Win]::ShowWindow($ue.MainWindowHandle, 6) | Out-Null  # SW_MINIMIZE
  }

  foreach ($v in 'MAYA_MODULE_PATH', 'LUV_IPC_SUFFIX') { Remove-Item "Env:$v" -ErrorAction SilentlyContinue }
  $prefsBefore = Enter-MayaSandbox -Root $root -MayaVersion $mayaTarget.Version  # no installed module auto-loads here
  # Loaded by name from the plug-in path: Maya trusts that folder, while a
  # full path outside it stops on Maya's untrusted plug-in question.
  $env:MAYA_PLUG_IN_PATH = Split-Path -Parent $mayaTarget.Plugin
  $env:LUV_PLUGIN_PATH = 'liveUnrealViewport'
  $env:LUV_EDITOR_PID = "$($ue.Id)"  # other editors may be running
  $env:LUV_GUI_OUT = $out
  $env:LUV_GUI_SCRIPT = Join-Path $gui $Script
  $env:MAYA_VP2_DEVICE_OVERRIDE = $Device
  $env:MAYA_NO_HOME = '1'
  $env:MAYA_DISABLE_CIP = '1'
  $env:MAYA_DISABLE_CER = '1'
  $env:MAYA_DISABLE_ADP = '1'
  $maya = Start-Process -FilePath (Join-Path $mayaTarget.Location 'bin\maya.exe') `
    -ArgumentList @('-script', "`"$(Join-Path $gui 'run_gui_script.mel')`"", '-log', "`"$(Join-Path $root 'maya.log')`"") -PassThru
  if (-not $maya.WaitForExit(600000)) { Stop-Process -Id $maya.Id -Force; 'Maya did not finish within 10 minutes' }
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
  if ($null -ne $prefsBefore) { $prefsOk = Exit-MayaSandbox $prefsBefore }
  Remove-Item Env:MAYA_APP_DIR, Env:MAYA_PLUG_IN_PATH -ErrorAction SilentlyContinue
}
$resultFile = Join-Path $out 'result.json'
if (Test-Path $resultFile) { Get-Content $resultFile -Raw } else { "no result.json (see $root\maya.log)" }
if (-not $prefsOk) { exit 1 }
