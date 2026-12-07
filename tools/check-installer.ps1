# Checks the installer (tools/make-installer.ps1) in a sandbox, without
# touching the real engine, Maya preferences or the installed apps list:
#  1. extracts build/installer/LiveUnrealViewport-Setup.exe
#  2. runs its install.ps1 into sandbox folders (two stand-in engine folders,
#     a Maya user folder that already has a plug-in preference, an install
#     folder, UE projects that turn the plugin off: one in the projects
#     folder, one only in the editor's recent projects), then once more as an
#     upgrade that turns the plugin on in those projects, and checks the files
#  3. opens a blank UE project that takes the installed plugin from the
#     stand-in engine's Marketplace folder (AdditionalPluginDirectories) and
#     starts Maya with MAYA_APP_DIR set to the sandbox and nothing else:
#     tests/gui/install_check.py checks the plug-in loads by itself, has the
#     installed version and connects
#  4. uninstalls and checks everything is gone and the other preference stays
#   tools/check-installer.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore] [-MayaLocation <Maya folder>]
# -MayaLocation picks the Maya that runs step 3 (default Maya 2026).
# Results in build/installer-check/. Exit code 0 on a pass.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$MayaLocation = '',  # Maya 2022, 2024 or 2026 (the default); see tools/maya-version.ps1
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config 'Release'
$setup = Join-Path $repo 'build\installer\LiveUnrealViewport-Setup.exe'
if (-not (Test-Path $setup)) { throw "no installer (run tools/make-installer.ps1)" }
$root = Join-Path $repo 'build\installer-check'
$extract = Join-Path $root 'extract'
$engine = Join-Path $root 'UE'
$engine2 = Join-Path $root 'UE second'
$projects = Join-Path $root 'projects'
$recent = Join-Path $root 'EditorSettings.ini'
$mayaApp = Join-Path $root 'mayaapp'
$prog = Join-Path $root 'prog'
$proj = Join-Path $root 'LuvInstalled'
$out = Join-Path $root 'out'
$gui = Join-Path $repo 'maya\liveUnrealViewport\tests\gui'

Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
# The installer turns auto-load on in every supported Maya installed here;
# the Maya that runs the check keeps a preference of its own as well.
$checkVersion = $mayaTarget.Version
$installedMaya = @($LuvMayaVersions | Where-Object { Test-Path (Join-Path (Get-MayaLocation $_) 'bin\maya.exe') })
New-Item -ItemType Directory -Force $extract, $engine, $engine2, "$mayaApp\$checkVersion\prefs", $prog, $out | Out-Null
# Projects that turn the plugin off, written as the editor writes them (tabs, CRLF, no BOM).
$offText = (@('{', "`t`"FileVersion`": 3,", "`t`"EngineAssociation`": `"5.4`",", "`t`"Plugins`": [",
  "`t`t{", "`t`t`t`"Name`": `"ModelingToolsEditorMode`",", "`t`t`t`"Enabled`": false", "`t`t},",
  "`t`t{", "`t`t`t`"Name`": `"LiveUnrealViewport`",", "`t`t`t`"Enabled`": false", "`t`t}", "`t]", '}') -join "`r`n")
$onText = $offText.Replace("`"LiveUnrealViewport`",`r`n`t`t`t`"Enabled`": false", "`"LiveUnrealViewport`",`r`n`t`t`t`"Enabled`": true")
$offProjects = @((Join-Path $projects 'OffHere\OffHere.uproject'), (Join-Path $root 'elsewhere\OffRecent\OffRecent.uproject'))
foreach ($f in $offProjects) { New-Item -ItemType Directory -Force (Split-Path $f) | Out-Null; [IO.File]::WriteAllText($f, $offText) }
Set-Content $recent @('[/Script/UnrealEd.EditorSettings]',
  "RecentlyOpenedProjectFiles=(ProjectName=`"$($offProjects[1].Replace('\', '/'))`",LastOpenTime=2026.12.07-00.00.00)") -Encoding ascii
$otherPref = 'evalDeferred("autoLoadPlugin(\"\", \"modelingToolkit\", \"modelingToolkit\")");'
Set-Content "$mayaApp\$checkVersion\prefs\pluginPrefs.mel" @("//Maya Preference $checkVersion (Release 1)", '//', '//', $otherPref) -Encoding ascii
function Get-Prefs([string]$version) { $f = "$mayaApp\$version\prefs\pluginPrefs.mel"; if (Test-Path $f) { @(Get-Content $f) } else { @() } }

$checks = [ordered]@{}
function Check([string]$name, $value) { $checks[$name] = [bool]$value }

$p = Start-Process $setup -ArgumentList @('/Q', "/T:$extract", '/C') -Wait -PassThru
Check 'setup extracts install.ps1 and payload.zip' (($p.ExitCode -eq 0) -and (Test-Path "$extract\install.ps1") -and (Test-Path "$extract\payload.zip"))

$installArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "$extract\install.ps1", '-Quiet', '-NoRegister',
  '-EngineDir', "$engine;$engine2", '-MayaAppDir', $mayaApp, '-InstallDir', $prog, '-ProjectsDir', $projects, '-RecentProjects', $recent)
& powershell.exe @installArgs | Out-File (Join-Path $root 'install1.log')
Check 'install exit code 0' ($LASTEXITCODE -eq 0)
Check 'quiet install leaves the projects alone' (-not ($offProjects | Where-Object { [IO.File]::ReadAllText($_) -cne $offText }))
& powershell.exe @installArgs -EnableInProjects | Out-File (Join-Path $root 'install2.log')
Check 'reinstall exit code 0' ($LASTEXITCODE -eq 0)
foreach ($f in $offProjects) {
  Check "plugin turned on in $(Split-Path -Leaf $f), the rest kept" ([IO.File]::ReadAllText($f) -ceq $onText)
}

$plugin = Join-Path $engine 'Engine\Plugins\Marketplace\LiveUnrealViewport'
$module = Join-Path $mayaApp 'modules\LiveUnrealViewport'
$prefs = Get-Prefs $checkVersion
$plugin2 = Join-Path $engine2 'Engine\Plugins\Marketplace\LiveUnrealViewport'
Check 'UE plugin installed' (Test-Path "$plugin\Binaries\Win64\UnrealEditor-LiveUnrealViewportEditor.dll")
Check 'UE plugin installed in the second engine' (Test-Path "$plugin2\Binaries\Win64\UnrealEditor-LiveUnrealViewportEditor.dll")
Check 'UE plugin enabled by default' ((Get-Content "$plugin\LiveUnrealViewport.uplugin" -Raw | ConvertFrom-Json).EnabledByDefault -eq $true)
Check 'Maya module installed' (Test-Path "$mayaApp\modules\LiveUnrealViewport.mod")
foreach ($ver in $LuvMayaVersions) {
  Check "Maya $ver plug-in installed" ((Test-Path "$module\plug-ins\$ver\liveUnrealViewport.mll") -and (Test-Path "$module\plug-ins\$ver\shaders\luvComposite.fx"))
}
foreach ($ver in $installedMaya) {
  Check "auto-load preference once in Maya $ver" (@(Get-Prefs $ver | Where-Object { $_ -match '\\"liveUnrealViewport\\"' }).Count -eq 1)
}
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
  $maya = Start-Process -FilePath (Join-Path $mayaTarget.Location 'bin\maya.exe') `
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
$prefs = Get-Prefs $checkVersion
Check 'UE plugin removed' (-not (Test-Path $plugin) -and -not (Test-Path $plugin2))
Check 'Maya module removed' (-not (Test-Path $module) -and -not (Test-Path "$mayaApp\modules\LiveUnrealViewport.mod"))
foreach ($ver in $installedMaya) {
  Check "auto-load preference removed in Maya $ver" (-not (Get-Prefs $ver | Where-Object { $_ -match '\\"liveUnrealViewport\\"' }))
}
Check 'other preference still kept' ($prefs -contains $otherPref)
Check 'install folder removed' (-not (Test-Path $prog))

$fail = 0
foreach ($k in $checks.Keys) { "{0,-5} {1}" -f $(if ($checks[$k]) { 'PASS' } else { $fail++; 'FAIL' }), $k }
if ($fail) { "$fail FAILED"; exit 1 }
'ALL PASS'
exit 0
