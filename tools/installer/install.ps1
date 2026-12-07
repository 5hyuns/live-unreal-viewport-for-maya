# Live Unreal Viewport installer: installs the UE plugin and the Maya module
# together, from payload.zip next to this script (built by
# tools/make-installer.ps1), or removes both with -Uninstall.
#
#   UE plugin   -> <UE 5.4>\Engine\Plugins\Marketplace\LiveUnrealViewport, in every UE 5.4
#                  found on this computer, enabled in every project
#   Maya module -> <Documents>\maya\modules\LiveUnrealViewport(.mod), one plug-in per Maya
#                  version (2022, 2024, 2026); it loads when each installed one of them starts
#   guide, notices, this script (for removal) -> <Program Files>\Live Unreal Viewport
# Projects whose .uproject turns the plugin off (Documents\Unreal Projects and
# the editor's recent projects) are listed, and turned on when the user agrees.
#
# Options (all optional; the defaults find the installed programs):
#   -EngineDir D    UE 5.4 folder (the one that holds Engine\); several separated by ';'
#   -MayaAppDir D   Maya's user folder (default: MAYA_APP_DIR, else Documents\maya)
#   -InstallDir D   where the guide and the removal script go
#   -ProjectsDir D  folder of UE projects to look through (default: Documents\Unreal Projects)
#   -RecentProjects F  the editor's settings file that lists its recent projects
#                   (default: the UE 5.4 one in LOCALAPPDATA)
#   -EnableInProjects  turn the plugin on in those projects without asking
#   -Quiet          no dialogs; errors end the script with exit code 1
#   -NoRegister     no entry in Windows' installed apps list
#   -Uninstall      removes what an earlier install wrote (paths from its manifest)
param(
  [string]$EngineDir = '',
  [string]$MayaAppDir = '',
  [string]$InstallDir = '',
  [string]$ProjectsDir = '',
  [string]$RecentProjects = '',
  [switch]$EnableInProjects,
  [switch]$Quiet,
  [switch]$NoRegister,
  [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'

# The installer's stub is 32-bit; Program Files, the registry and the
# process list are only right in a 64-bit PowerShell.
if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
  $ps64 = Join-Path $env:WINDIR 'SysNative\WindowsPowerShell\v1.0\powershell.exe'
  $forward = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
  foreach ($k in $PSBoundParameters.Keys) {
    $v = $PSBoundParameters[$k]
    if ($v -is [switch]) { if ($v) { $forward += "-$k" } } else { $forward += @("-$k", "`"$v`"") }
  }
  $p = Start-Process $ps64 -ArgumentList $forward -Wait -PassThru -WindowStyle Hidden
  exit $p.ExitCode
}

$ProductName = 'Live Unreal Viewport'
$UninstallKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LiveUnrealViewport'
# The Maya versions the module has a plug-in for (LiveUnrealViewport.mod).
$MayaVersions = @('2022', '2024', '2026')
$UeVersion = '5.4'
$AutoLoadLine = 'evalDeferred("autoLoadPlugin(\"\", \"liveUnrealViewport\", \"liveUnrealViewport\")");'

Add-Type -AssemblyName System.Windows.Forms

function Show-Message([string]$text, [string]$icon = 'Information', [string]$buttons = 'OK') {
  if ($Quiet) { return 'OK' }
  [System.Windows.Forms.MessageBox]::Show($text, $ProductName, $buttons, $icon).ToString()
}

function Stop-WithError([string]$text) {
  Write-Host "ERROR: $text" -ForegroundColor Red
  Show-Message $text 'Error' | Out-Null
  exit 1
}

function Test-Admin {
  ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Test-Writable([string]$dir) {
  try {
    New-Item -ItemType Directory -Force $dir | Out-Null
    $probe = Join-Path $dir ".luv-write-test-$PID"
    Set-Content $probe 'x'
    Remove-Item $probe
    return $true
  } catch { return $false }
}

# HKLM through the 64-bit view, also from a 32-bit host.
function Get-Hklm64 { [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', 'Registry64') }

function Test-Engine([string]$dir) { $dir -and (Test-Path (Join-Path $dir 'Engine\Binaries\Win64\UnrealEditor.exe')) }

# Every UE 5.4 on this computer: the registry, the Epic Games Launcher's list
# and the default folder can each name a different one (a moved or second
# install), and the editor the user starts may be any of them.
function Find-Engines {
  $candidates = @()
  $key = (Get-Hklm64).OpenSubKey("SOFTWARE\EpicGames\Unreal Engine\$UeVersion")
  if ($key) { $candidates += $key.GetValue('InstalledDirectory') }
  $launcher = Join-Path $env:ProgramData 'Epic\UnrealEngineLauncher\LauncherInstalled.dat'
  if (Test-Path $launcher) {
    try {
      $list = (Get-Content $launcher -Raw | ConvertFrom-Json).InstallationList
      $candidates += @($list | Where-Object { $_.AppName -eq "UE_$UeVersion" } | ForEach-Object { $_.InstallLocation })
    } catch { }
  }
  $candidates += Join-Path $env:ProgramFiles "Epic Games\UE_$UeVersion"
  $found = @()
  foreach ($dir in $candidates) {
    if (-not (Test-Engine $dir)) { continue }
    $full = [IO.Path]::GetFullPath($dir).TrimEnd('\')
    if (-not ($found | Where-Object { [string]::Equals($_, $full, [StringComparison]::OrdinalIgnoreCase) })) { $found += $full }
  }
  if ($found -or $Quiet) { return $found }
  $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
  $dialog.Description = "Unreal Engine $UeVersion was not found. Choose its folder, for example C:\Program Files\Epic Games\UE_$UeVersion."
  if ($dialog.ShowDialog() -eq 'OK' -and (Test-Engine $dialog.SelectedPath)) { return @($dialog.SelectedPath) }
  return @()
}

# The UE projects the user works with: those in the projects folder and those
# the editor lists as recently opened (they can be anywhere).
function Find-Projects([string]$projectsDir, [string]$recentFile) {
  $files = @(Get-ChildItem $projectsDir -Directory -ErrorAction SilentlyContinue |
    ForEach-Object { Get-ChildItem $_.FullName -Filter *.uproject -File -ErrorAction SilentlyContinue } |
    ForEach-Object { $_.FullName })
  if ($recentFile -and (Test-Path $recentFile)) {
    foreach ($line in Get-Content $recentFile) {
      if ($line -match '^RecentlyOpenedProjectFiles=\(ProjectName="([^"]+)"') { $files += $Matches[1] -replace '/', '\' }
    }
  }
  $unique = @()
  foreach ($f in $files) {
    if (-not (Test-Path $f -PathType Leaf)) { continue }
    $full = [IO.Path]::GetFullPath($f)
    if (-not ($unique | Where-Object { [string]::Equals($_, $full, [StringComparison]::OrdinalIgnoreCase) })) { $unique += $full }
  }
  return $unique
}

# The plugin's entry in a .uproject that turns it off, as a regex over the
# file's text (the editor writes "Name" before "Enabled" in each entry).
$DisabledEntry = '(\{[^{}]*"Name"\s*:\s*"LiveUnrealViewport"[^{}]*"Enabled"\s*:\s*)false'

function Test-ProjectDisables([string]$file) {
  try { [IO.File]::ReadAllText($file) -match $DisabledEntry } catch { $false }
}

# Turns the entry on, keeping the rest of the file as the editor wrote it.
function Enable-InProject([string]$file) {
  try {
    $bytes = [IO.File]::ReadAllBytes($file)
    $bom = $bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF
    $text = [IO.File]::ReadAllText($file)
    [IO.File]::WriteAllText($file, ([regex]$DisabledEntry).Replace($text, '${1}true'), (New-Object Text.UTF8Encoding($bom)))
    return $true
  } catch { return $false }
}

function Get-DefaultMayaAppDir {
  if ($env:MAYA_APP_DIR) { return $env:MAYA_APP_DIR }
  Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'maya'
}

# Maya rewrites its plug-in preferences when it quits and holds the plug-in
# file open; a running editor holds the UE plugin's files. A running Maya
# matters only when the Maya user folder is the user's own one (Documents\maya
# or MAYA_APP_DIR): Maya does not touch another folder given with -MayaAppDir.
function Test-OwnMayaAppDir([string]$mayaApp) {
  if (-not $mayaApp) { return $true }
  $full = [IO.Path]::GetFullPath($mayaApp).TrimEnd('\')
  $own = @((Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'maya'))
  if ($env:MAYA_APP_DIR) { $own += $env:MAYA_APP_DIR }
  foreach ($dir in $own) {
    if ([string]::Equals($full, [IO.Path]::GetFullPath($dir).TrimEnd('\'), [StringComparison]::OrdinalIgnoreCase)) { return $true }
  }
  return $false
}

function Wait-ProgramsClosed([string[]]$engines, [string]$mayaApp) {
  while ($true) {
    $running = @()
    if ((Test-OwnMayaAppDir $mayaApp) -and (Get-Process maya -ErrorAction SilentlyContinue)) { $running += 'Maya' }
    $editors = Get-Process UnrealEditor, UnrealEditor-Cmd -ErrorAction SilentlyContinue | Where-Object {
      $path = $_.Path
      $path -and ($engines | Where-Object { $_ -and $path.StartsWith($_.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })
    }
    if ($editors) { $running += "Unreal Editor $UeVersion" }
    if (-not $running) { return }
    $text = "Close $($running -join ' and '), then press Retry."
    if ($Quiet) { Stop-WithError $text }
    if ((Show-Message $text 'Warning' 'RetryCancel') -ne 'Retry') { exit 1 }
  }
}

# The supported Maya versions installed on this computer.
function Find-MayaVersions {
  $found = @()
  foreach ($v in $MayaVersions) {
    $dirs = @(Join-Path $env:ProgramFiles "Autodesk\Maya$v")
    $key = (Get-Hklm64).OpenSubKey("SOFTWARE\Autodesk\Maya\$v\Setup\InstallPath")
    if ($key) { $dirs += $key.GetValue('MAYA_INSTALL_LOCATION') }
    if ($dirs | Where-Object { $_ -and (Test-Path (Join-Path $_ 'bin\maya.exe')) }) { $found += $v }
  }
  return $found
}

# Turns the plug-in's auto-load on in the given Maya versions' preferences,
# or off in every version's preferences that has it.
function Set-AutoLoad([string]$mayaApp, [bool]$on, [string[]]$versions = $MayaVersions) {
  foreach ($v in $versions) {
    $prefs = Join-Path $mayaApp "$v\prefs\pluginPrefs.mel"
    if (-not $on -and -not (Test-Path $prefs)) { continue }
    $lines = if (Test-Path $prefs) { @(Get-Content $prefs) } else { @("//Maya Preference $v", '//', '//') }
    $lines = @($lines | Where-Object { $_ -notmatch 'autoLoadPlugin\(\\"\\", \\"liveUnrealViewport\\"' })
    if ($on) { $lines += $AutoLoadLine }
    New-Item -ItemType Directory -Force (Split-Path $prefs) | Out-Null
    Set-Content -Path $prefs -Value $lines -Encoding ascii
  }
}

# Manifests before the one-copy-per-engine install name a single engine.
function Get-ManifestEngines([object]$manifest) { @(@($manifest.engineDirs) + @($manifest.engineDir) | Where-Object { $_ }) }
function Get-ManifestPlugins([object]$manifest) { @(@($manifest.uePlugins) + @($manifest.uePlugin) | Where-Object { $_ }) }

function Remove-Files([object]$manifest) {
  foreach ($path in @(Get-ManifestPlugins $manifest) + @($manifest.mayaModuleDir, $manifest.mayaModFile)) {
    if ($path -and (Test-Path $path)) { Remove-Item -Recurse -Force $path }
  }
  if ($manifest.mayaAppDir) { Set-AutoLoad $manifest.mayaAppDir $false }
}

# Elevation for the engine folder and the installed apps list. The Maya
# folder of the user who started the installer goes along explicitly.
function Request-Elevation([string[]]$extra) {
  $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"") + $extra
  $p = Start-Process powershell.exe -Verb RunAs -ArgumentList $argList -Wait -PassThru
  exit $p.ExitCode
}

if (-not $InstallDir) { $InstallDir = Join-Path $env:ProgramFiles $ProductName }
$manifestPath = Join-Path $InstallDir 'install.json'

# ---------------------------------------------------------------- uninstall
if ($Uninstall) {
  if (-not (Test-Path $manifestPath)) { Stop-WithError "$ProductName is not installed on this computer." }
  $manifest = Get-Content $manifestPath -Raw | ConvertFrom-Json
  $writable = -not (Get-ManifestPlugins $manifest | Where-Object { -not (Test-Writable (Split-Path $_)) })
  if (-not $writable -and -not (Test-Admin)) {
    Request-Elevation (@('-Uninstall', '-InstallDir', "`"$InstallDir`"") + $(if ($Quiet) { '-Quiet' }))
  }
  if (-not $Quiet -and (Show-Message "Remove $ProductName from Maya and Unreal Engine?" 'Question' 'YesNo') -ne 'Yes') { exit 1 }
  Wait-ProgramsClosed (Get-ManifestEngines $manifest) $manifest.mayaAppDir
  Remove-Files $manifest
  if ($manifest.registered) { (Get-Hklm64).DeleteSubKeyTree($UninstallKey, $false) }
  # The running script lives in the install folder: remove the rest now, the folder after exit.
  Get-ChildItem $InstallDir | Where-Object { $_.FullName -ne $PSCommandPath } | Remove-Item -Recurse -Force
  Start-Process cmd.exe -ArgumentList "/c ping -n 3 127.0.0.1 >nul & rmdir /s /q `"$InstallDir`"" -WindowStyle Hidden
  Write-Host "$ProductName removed."
  Show-Message "$ProductName was removed." | Out-Null
  exit 0
}

# ---------------------------------------------------------------- install
$payload = Join-Path $PSScriptRoot 'payload.zip'
if (-not (Test-Path $payload)) { Stop-WithError "The installer is incomplete. Download LiveUnrealViewport-Setup.exe again." }
if (-not $MayaAppDir) { $MayaAppDir = Get-DefaultMayaAppDir }
if (-not $ProjectsDir) { $ProjectsDir = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Unreal Projects' }
if (-not $RecentProjects) { $RecentProjects = Join-Path $env:LOCALAPPDATA "UnrealEngine\$UeVersion\Saved\Config\WindowsEditor\EditorSettings.ini" }
$engines = if ($EngineDir) { @($EngineDir -split ';' | Where-Object { $_ }) } else { @(Find-Engines) }
if (-not $engines) { Stop-WithError "Unreal Engine $UeVersion was not found. Install it from the Epic Games Launcher (or choose its folder), then run the installer again." }
$engines = @($engines | ForEach-Object { (Resolve-Path $_).Path.TrimEnd('\') })

$marketplaces = @($engines | ForEach-Object { Join-Path $_ 'Engine\Plugins\Marketplace' })
$blocked = @($marketplaces + @($InstallDir) | Where-Object { -not (Test-Writable $_) })
if ($blocked) {
  if (Test-Admin) { Stop-WithError "Cannot write to $($blocked -join ', '). Run the installer as an administrator." }
  Request-Elevation (@('-EngineDir', "`"$($engines -join ';')`"", '-MayaAppDir', "`"$MayaAppDir`"", '-InstallDir', "`"$InstallDir`"",
      '-ProjectsDir', "`"$ProjectsDir`"", '-RecentProjects', "`"$RecentProjects`"") +
    $(if ($Quiet) { '-Quiet' }) + $(if ($NoRegister) { '-NoRegister' }) + $(if ($EnableInProjects) { '-EnableInProjects' }))
}

# The plug-in loads by itself in every supported Maya found here; with none
# found, in all of them once they are installed.
$mayaFound = @(Find-MayaVersions)
$autoLoadVersions = if ($mayaFound) { $mayaFound } else { $MayaVersions }
$supported = "Maya " + ($MayaVersions -join ', ')
$intro = "This installs $ProductName for $supported and Unreal Engine $UeVersion.`n`n" +
  "Unreal plugin: " + (($marketplaces | ForEach-Object { "$_\LiveUnrealViewport" }) -join "`n               ") +
  "`nMaya plug-in: $MayaAppDir\modules`nUser guide: $InstallDir`n`n" +
  "Close Maya and Unreal Editor before you continue." +
  $(if ($mayaFound) { "`n`nFound: Maya $($mayaFound -join ', ')." } else { "`n`nNo supported Maya ($($MayaVersions -join ', ')) was found. The Maya plug-in is installed anyway and loads when one of them starts." })
if ((Show-Message $intro 'Information' 'OKCancel') -notin @('OK')) { exit 1 }
Wait-ProgramsClosed $engines $MayaAppDir

$work = Join-Path $env:TEMP "luv-install-$PID"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
# .NET directly: Expand-Archive can resolve to another PowerShell's module.
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::ExtractToDirectory($payload, $work)

# An earlier install, wherever it went, is removed first.
if (Test-Path $manifestPath) {
  Write-Host 'Removing the earlier version...'
  Remove-Files (Get-Content $manifestPath -Raw | ConvertFrom-Json)
}

$uePlugins = @($marketplaces | ForEach-Object { Join-Path $_ 'LiveUnrealViewport' })
$modules = Join-Path $MayaAppDir 'modules'
$mayaModuleDir = Join-Path $modules 'LiveUnrealViewport'
$mayaModFile = Join-Path $modules 'LiveUnrealViewport.mod'
foreach ($old in $uePlugins + @($mayaModuleDir, $mayaModFile)) {
  if (Test-Path $old) { Remove-Item -Recurse -Force $old }
}

foreach ($uePlugin in $uePlugins) {
  Write-Host "Installing the UE plugin to $uePlugin"
  Copy-Item -Recurse (Join-Path $work 'ue\LiveUnrealViewport') $uePlugin
}
Write-Host "Installing the Maya module to $modules"
New-Item -ItemType Directory -Force $modules | Out-Null
Copy-Item -Recurse (Join-Path $work 'maya\LiveUnrealViewport') $mayaModuleDir
Copy-Item (Join-Path $work 'maya\LiveUnrealViewport.mod') $mayaModFile
Set-AutoLoad $MayaAppDir $true $autoLoadVersions

New-Item -ItemType Directory -Force $InstallDir | Out-Null
foreach ($f in @('user-guide.md', 'THIRD_PARTY_NOTICES.txt')) { Copy-Item (Join-Path $work $f) $InstallDir -Force }
if ($PSCommandPath -ne (Join-Path $InstallDir 'uninstall.ps1')) { Copy-Item $PSCommandPath (Join-Path $InstallDir 'uninstall.ps1') -Force }
$version = (Get-Content (Join-Path $uePlugins[0] 'LiveUnrealViewport.uplugin') -Raw | ConvertFrom-Json).VersionName
$manifest = [ordered]@{
  version = $version; engineDirs = @($engines); uePlugins = @($uePlugins)
  mayaAppDir = $MayaAppDir; mayaModuleDir = $mayaModuleDir; mayaModFile = $mayaModFile
  mayaVersions = @($autoLoadVersions); registered = (-not $NoRegister); installed = (Get-Date).ToString('s')
}
$manifest | ConvertTo-Json | Set-Content $manifestPath -Encoding utf8

if (-not $NoRegister) {
  $key = (Get-Hklm64).CreateSubKey($UninstallKey)
  $key.SetValue('DisplayName', $ProductName)
  $key.SetValue('DisplayVersion', [string]$version)
  $key.SetValue('InstallLocation', $InstallDir)
  $key.SetValue('UninstallString', "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$InstallDir\uninstall.ps1`" -Uninstall -InstallDir `"$InstallDir`"")
  $key.SetValue('NoModify', 1, 'DWord')
  $key.SetValue('NoRepair', 1, 'DWord')
  $key.Close()
}
Remove-Item -Recurse -Force $work

# A project's own copy of the plugin wins over the installed one, and an
# older copy cannot talk to the new Maya module.
$projectFiles = @(Find-Projects $ProjectsDir $RecentProjects)
$copies = @($projectFiles | ForEach-Object { Join-Path (Split-Path $_) 'Plugins\LiveUnrealViewport' } | Where-Object { Test-Path $_ })

# An entry that turns the plugin off in a project wins over "enabled by
# default": the editor opens that project without the plugin.
$disabling = @($projectFiles | Where-Object { Test-ProjectDisables $_ })
$turnedOn = @(); $stillOff = @()
if ($disabling) {
  $ask = "The Live Unreal Viewport plugin is turned off in these Unreal projects, so their editor cannot serve Maya:`n" +
    ($disabling -join "`n") + "`n`nTurn it on in them?"
  $yes = $EnableInProjects -or (-not $Quiet -and (Show-Message $ask 'Question' 'YesNo') -eq 'Yes')
  foreach ($p in $disabling) {
    if ($yes -and (Enable-InProject $p)) { $turnedOn += $p } else { $stillOff += $p }
  }
}

$done = "$ProductName $version is installed.`n`nStart Unreal Editor $UeVersion with your project and Maya ($($autoLoadVersions -join ', ')), " +
  "then in Maya open Live Unreal > Live Panel..., choose the editor and the viewport, and press Start Live.`n`n" +
  "User guide: Live Unreal > Help in Maya, or $InstallDir\user-guide.md"
if ($copies) {
  $done += "`n`nThese projects carry their own copy of the plugin, which is used instead of the installed one. " +
    "To use the installed version, delete the Plugins\LiveUnrealViewport folder in these projects:`n" + ($copies -join "`n")
}
if ($turnedOn) { $done += "`n`nThe plugin is now turned on in:`n" + ($turnedOn -join "`n") }
if ($stillOff) {
  $done += "`n`nThe plugin stays turned off in these projects; turn it on in Edit > Plugins in their editor:`n" + ($stillOff -join "`n")
}
Write-Host $done
Show-Message $done | Out-Null
exit 0
