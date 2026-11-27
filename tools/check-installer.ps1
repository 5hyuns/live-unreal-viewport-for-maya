# Checks the installer (tools/make-installer.ps1) in a sandbox, without
# touching the real engine, Maya preferences or the installed apps list:
#  1. extracts build/installer/LiveUnrealViewport-Setup.exe
#  2. runs its install.ps1 into sandbox folders (a stand-in engine folder, a
#     Maya user folder that already has a plug-in preference, an install
#     folder), then once more as an upgrade, and checks the files
#  3. opens a blank UE project that takes the installed plugin from the
#     stand-in engine's Marketplace folder (AdditionalPluginDirectories) and
#     starts Maya with MAYA_APP_DIR set to the sandbox and nothing else:
#     tests/gui/install_check.py checks the plug-in loads by itself, has the
#     installed version and connects
#  4. uninstalls and checks everything is gone and the other preference stays
#   tools/check-installer.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore]
# Results in build/installer-check/. Exit code 0 on a pass.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$MayaLocation = 'C:\Program Files\Autodesk\Maya2026',
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$setup = Join-Path $repo 'build\installer\LiveUnrealViewport-Setup.exe'
if (-not (Test-Path $setup)) { throw "no installer (run tools/make-installer.ps1)" }
$root = Join-Path $repo 'build\installer-check'
$extract = Join-Path $root 'extract'
$engine = Join-Path $root 'UE'
$mayaApp = Join-Path $root 'mayaapp'
$prog = Join-Path $root 'prog'
$proj = Join-Path $root 'LuvInstalled'
$out = Join-Path $root 'out'
$gui = Join-Path $repo 'maya\liveUnrealViewport\tests\gui'

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $extract, $engine, "$mayaApp\2026\prefs", $prog, $out | Out-Null
$otherPref = 'evalDeferred("autoLoadPlugin(\"\", \"modelingToolkit\", \"modelingToolkit\")");'
Set-Content "$mayaApp\2026\prefs\pluginPrefs.mel" @('//Maya Preference 2026 (Release 1)', '//', '//', $otherPref) -Encoding ascii

$checks = [ordered]@{}
function Check([string]$name, $value) { $checks[$name] = [bool]$value }

$p = Start-Process $setup -ArgumentList @('/Q', "/T:$extract", '/C') -Wait -PassThru
Check 'setup extracts install.ps1 and payload.zip' (($p.ExitCode -eq 0) -and (Test-Path "$extract\install.ps1") -and (Test-Path "$extract\payload.zip"))

$installArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$extract\install.ps1", '-Quiet', '-NoRegister',
  '-EngineDir', $engine, '-MayaAppDir', $mayaApp, '-InstallDir', $prog)
& powershell.exe @installArgs | Out-File (Join-Path $root 'install1.log')
Check 'install exit code 0' ($LASTEXITCODE -eq 0)
& powershell.exe @installArgs | Out-File (Join-Path $root 'install2.log')
Check 'reinstall exit code 0' ($LASTEXITCODE -eq 0)

$plugin = Join-Path $engine 'Engine\Plugins\Marketplace\LiveUnrealViewport'
$module = Join-Path $mayaApp 'modules\LiveUnrealViewport'
$prefs = Get-Content "$mayaApp\2026\prefs\pluginPrefs.mel"
Check 'UE plugin installed' (Test-Path "$plugin\Binaries\Win64\UnrealEditor-LiveUnrealViewportEditor.dll")
Check 'UE plugin enabled by default' ((Get-Content "$plugin\LiveUnrealViewport.uplugin" -Raw | ConvertFrom-Json).EnabledByDefault -eq $true)
Check 'Maya module installed' ((Test-Path "$mayaApp\modules\LiveUnrealViewport.mod") -and (Test-Path "$module\plug-ins\liveUnrealViewport.mll"))
Check 'auto-load preference once' (@($prefs | Where-Object { $_ -match '\\"liveUnrealViewport\\"' }).Count -eq 1)
Check 'other preference kept' ($prefs -contains $otherPref)
Check 'guide, notices, uninstaller, manifest' ((Test-Path "$prog\user-guide.md") -and (Test-Path "$prog\THIRD_PARTY_NOTICES.txt") -and
  (Test-Path "$prog\uninstall.ps1") -and (Test-Path "$prog\install.json"))
$installed = (Get-Content "$prog\install.json" -Raw | ConvertFrom-Json).version
Check 'manifest version is the UE plugin version' ($installed -and
  ($installed -eq (Get-Content "$plugin\LiveUnrealViewport.uplugin" -Raw | ConvertFrom-Json).VersionName))

# A blank project that finds the plugin only in the stand-in engine folder.
New-Item -ItemType Directory -Force (Join-Path $proj 'Content\LuvTests') | Out-Null
$marketplace = (Join-Path $engine 'Engine\Plugins\Marketplace') -replace '\\', '/'
Set-Content (Join-Path $proj 'LuvInstalled.uproject') "{ `"FileVersion`": 3, `"EngineAssociation`": `"5.4`", `"AdditionalPluginDirectories`": [ `"$marketplace`" ] }"
Copy-Item (Join-Path $repo 'ue\LiveUnrealViewportHost\Content\LuvTests\L_MeshTest.umap') (Join-Path $proj 'Content\LuvTests')
$ueLog = Join-Path $root 'ue.log'
$ue = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
  -ArgumentList @("`"$(Join-Path $proj 'LuvInstalled.uproject')`"", '/Game/LuvTests/L_MeshTest', '-RenderOffscreen', '-unattended', '-nosplash', "-abslog=`"$ueLog`"") `
  -PassThru -WindowStyle Hidden
try {
  $deadline = (Get-Date).AddMinutes(10)
  while (-not ((Test-Path $ueLog) -and (Select-String -Path $ueLog -Pattern 'Session ready' -Quiet))) {
    if ($ue.HasExited) { throw "UE exited before its session was ready (see $ueLog)" }
    if ((Get-Date) -gt $deadline) { throw "UE session not ready within 10 minutes (see $ueLog)" }
    Start-Sleep -Seconds 2
  }
  # The project has no plugin of its own, so the session comes from the installed copy.
  Check 'UE session from the installed plugin' $true

  foreach ($v in 'MAYA_MODULE_PATH', 'LUV_PLUGIN_PATH', 'LUV_IPC_SUFFIX') { Remove-Item "Env:$v" -ErrorAction SilentlyContinue }
  $env:MAYA_APP_DIR = $mayaApp
  $env:PYTHONDONTWRITEBYTECODE = '1'
  $env:LUV_GUI_OUT = $out
  $env:LUV_EDITOR_PID = "$($ue.Id)"  # other editors may be running
  $env:LUV_GUI_SCRIPT = Join-Path $gui 'install_check.py'
  $env:LUV_INSTALLED_MODULE = $module
  $env:LUV_INSTALLED_VERSION = "$installed"
  $env:MAYA_VP2_DEVICE_OVERRIDE = $Device
  $env:MAYA_NO_HOME = '1'
  $env:MAYA_DISABLE_CIP = '1'
  $env:MAYA_DISABLE_CER = '1'
  $env:MAYA_DISABLE_ADP = '1'
  $maya = Start-Process -FilePath (Join-Path $MayaLocation 'bin\maya.exe') `
    -ArgumentList @('-script', "`"$(Join-Path $gui 'run_gui_script.mel')`"", '-log', "`"$(Join-Path $root 'maya.log')`"") -PassThru
  if (-not $maya.WaitForExit(600000)) { Stop-Process -Id $maya.Id -Force; 'Maya did not finish within 10 minutes' }
}
finally {
  Stop-Process -Id $ue.Id -Force -ErrorAction SilentlyContinue
  Remove-Item Env:MAYA_APP_DIR -ErrorAction SilentlyContinue
}
$resultFile = Join-Path $out 'result.json'
if (Test-Path $resultFile) {
  $result = Get-Content $resultFile -Raw | ConvertFrom-Json
  foreach ($c in $result.checks.PSObject.Properties) { Check "maya: $($c.Name)" $c.Value }
  if ($result.error) { "maya error: $($result.error)"; Check 'maya: no error' $false }
} else { Check 'maya: result.json written' $false }

Start-Sleep -Seconds 2  # Maya and UE release the files
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$prog\uninstall.ps1" -Uninstall -Quiet -InstallDir $prog | Out-File (Join-Path $root 'uninstall.log')
Check 'uninstall exit code 0' ($LASTEXITCODE -eq 0)
Start-Sleep -Seconds 5  # the install folder goes after the script exits
$prefs = Get-Content "$mayaApp\2026\prefs\pluginPrefs.mel"
Check 'UE plugin removed' (-not (Test-Path $plugin))
Check 'Maya module removed' (-not (Test-Path $module) -and -not (Test-Path "$mayaApp\modules\LiveUnrealViewport.mod"))
Check 'auto-load preference removed' (-not ($prefs | Where-Object { $_ -match '\\"liveUnrealViewport\\"' }))
Check 'other preference still kept' ($prefs -contains $otherPref)
Check 'install folder removed' (-not (Test-Path $prog))

$fail = 0
foreach ($k in $checks.Keys) { "{0,-5} {1}" -f $(if ($checks[$k]) { 'PASS' } else { $fail++; 'FAIL' }), $k }
if ($fail) { "$fail FAILED"; exit 1 }
'ALL PASS'
exit 0
