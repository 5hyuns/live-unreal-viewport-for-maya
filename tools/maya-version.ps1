# Dot-sourced by the scripts that build, test or package the Maya plug-in:
# the Maya versions the plug-in supports, and where each version's build is.
#
#   $maya = Resolve-Maya -MayaLocation $MayaLocation   # '' or omitted: Maya 2026
#   $maya.Version    '2022', '2024' or '2026' (read from the Maya headers)
#   $maya.Location   the Maya install folder
#   $maya.Build      the plug-in's CMake build folder for that version
#   $maya.Plugin     <build>\maya\liveUnrealViewport\<config>\liveUnrealViewport.mll (Get-PluginPath)
#
# Build folders: build\ is Maya 2026 (it also holds the protocol tests and
# fake-ue / fake-maya); build\maya<version> for every other version, configured
# with cmake -S . -B build\maya<version> -DLUV_MAYA_VERSION=<version>.

$LuvMayaVersions = @('2022', '2024', '2026')
$LuvDefaultMayaVersion = '2026'

function Get-MayaLocation([string]$Version) {
  Join-Path $env:ProgramFiles "Autodesk\Maya$Version"
}

# The version of the Maya in a folder, from its MAYA_API_VERSION.
function Get-MayaVersion([string]$MayaLocation) {
  $types = Join-Path $MayaLocation 'include\maya\MTypes.h'
  if (Test-Path $types) {
    $m = Select-String -Path $types -Pattern '^#define MAYA_API_VERSION (\d{4})' | Select-Object -First 1
    if ($m) { return $m.Matches[0].Groups[1].Value }
  }
  if ($MayaLocation -match 'Maya(\d{4})') { return $Matches[1] }
  throw "cannot tell the Maya version of $MayaLocation"
}

function Get-MayaBuildDir([string]$Repo, [string]$Version) {
  if ($Version -eq $LuvDefaultMayaVersion) { return Join-Path $Repo 'build' }
  Join-Path $Repo "build\maya$Version"
}

function Resolve-Maya([string]$MayaLocation = '', [string]$Repo = (Split-Path -Parent $PSScriptRoot), [string]$Config = 'Release') {
  if (-not $MayaLocation) { $MayaLocation = Get-MayaLocation $LuvDefaultMayaVersion }
  $version = Get-MayaVersion $MayaLocation
  $build = Get-MayaBuildDir $Repo $version
  [pscustomobject]@{
    Version  = $version
    Location = $MayaLocation
    Build    = $build
    Plugin   = Join-Path $build "maya\liveUnrealViewport\$Config\liveUnrealViewport.mll"
  }
}
