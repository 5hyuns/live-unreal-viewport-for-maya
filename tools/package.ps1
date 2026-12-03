# Builds the whole package into dist/:
#   dist/maya/                 Maya module (Release plug-in and shaders for each Maya version, scripts)
#   dist/ue/LiveUnrealViewport UE plugin for UE 5.4 / Win64
#   dist/user-guide.md (also in the Maya module, for Help), dist/THIRD_PARTY_NOTICES.txt
#   tools/package.ps1 [-UnrealLocation 'C:\Program Files\Epic Games\UE_5.4'] [-WithPdb] [-SkipUe]
#                     [-MayaVersions 2022,2024,2026]
# The Maya plug-in is built for every version in -MayaVersions (default: all
# supported ones, tools/maya-version.ps1), each in its own build folder,
# configured here when it is not yet; each of these Maya versions must be
# installed (its headers and libraries are used).
# -WithPdb keeps the debug symbols; -SkipUe keeps the UE plugin already in
# dist/ue. Ends with tools/check-dist.py. Output stays on this machine; it is
# never published.
param(
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4',
  [switch]$WithPdb,
  [switch]$SkipUe,
  [string[]]$MayaVersions = @()
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $repo 'dist'
. (Join-Path $PSScriptRoot 'maya-version.ps1')
if (-not $MayaVersions) { $MayaVersions = $LuvMayaVersions }

function Invoke-Step([string]$what, [scriptblock]$step) {
  "== $what"
  & $step
  if ($LASTEXITCODE -ne 0) { throw "$what failed ($LASTEXITCODE)" }
}

# Everything but the UE plugin is rebuilt from scratch.
Get-ChildItem $dist -ErrorAction SilentlyContinue | Where-Object { -not ($SkipUe -and $_.Name -eq 'ue') } |
  Remove-Item -Recurse -Force

foreach ($v in $MayaVersions) {
  $location = Get-MayaLocation $v
  if (-not (Test-Path (Join-Path $location 'include\maya\MFnPlugin.h'))) { throw "Maya $v not found in $location" }
  $build = Get-MayaBuildDir $repo $v
  if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
    Invoke-Step "configure for Maya $v" { cmake -S $repo -B $build -G 'Visual Studio 17 2022' -A x64 "-DLUV_MAYA_VERSION=$v" "-DMAYA_LOCATION=$location" }
  }
  Invoke-Step "Maya $v plug-in (Release)" { cmake --build $build --config Release --target liveUnrealViewport }
  Invoke-Step "Maya $v module" { cmake --install $build --config Release --prefix $dist }
}
# The module file keeps the sections of the Maya versions in this package only.
$mod = Join-Path $dist 'maya\LiveUnrealViewport.mod'
$sections = (Get-Content $mod -Raw) -split '(?m)^(?=\+ )' | Where-Object {
  $_ -match '^\+ MAYAVERSION:(\d{4})' -and $MayaVersions -contains $Matches[1] }
Set-Content -Encoding ascii $mod (($sections | ForEach-Object { $_.TrimEnd() }) -join "`r`n`r`n")
if (-not $SkipUe) {
  Invoke-Step 'UE plugin' { & (Join-Path $PSScriptRoot 'package-ue.ps1') -UnrealLocation $UnrealLocation }
}

"== clean-up"
# Build intermediates (the package is used through its binaries) and Python caches.
Remove-Item -Recurse -Force (Join-Path $dist 'ue\LiveUnrealViewport\Intermediate') -ErrorAction SilentlyContinue
Get-ChildItem -Recurse -Directory $dist -Filter '__pycache__' | Remove-Item -Recurse -Force
if (-not $WithPdb) { Get-ChildItem -Recurse -File $dist -Filter '*.pdb' | Remove-Item -Force }

"== guide and notices"
Copy-Item (Join-Path $repo 'docs\user-guide.md') $dist
# The Maya menu's Help opens the copy inside the module.
Copy-Item (Join-Path $repo 'docs\user-guide.md') (Join-Path $dist 'maya\LiveUnrealViewport')
$notices = @(
  'Third-party software in this package',
  '',
  'The Maya plug-ins (maya/LiveUnrealViewport/plug-ins/<Maya version>/liveUnrealViewport.mll)',
  'include xxHash (https://github.com/Cyan4973/xxHash), under the following license:',
  ''
) + (Get-Content (Join-Path $repo 'third_party\xxhash\LICENSE'))
Set-Content -Encoding utf8 (Join-Path $dist 'THIRD_PARTY_NOTICES.txt') $notices

Invoke-Step 'dist check' { python (Join-Path $PSScriptRoot 'check-dist.py') $(if ($WithPdb) { '--with-pdb' }) }
"Package in $dist"
