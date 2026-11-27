# Builds the whole package into dist/:
#   dist/maya/                 Maya module (Release plug-in, shaders, scripts)
#   dist/ue/LiveUnrealViewport UE plugin for UE 5.4 / Win64
#   dist/user-guide.md (also in the Maya module, for Help), dist/THIRD_PARTY_NOTICES.txt
#   tools/package.ps1 [-UnrealLocation 'C:\Program Files\Epic Games\UE_5.4'] [-WithPdb] [-SkipUe]
# -WithPdb keeps the debug symbols; -SkipUe keeps the UE plugin already in
# dist/ue. Ends with tools/check-dist.py. Output stays on this machine; it is
# never published.
param(
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4',
  [switch]$WithPdb,
  [switch]$SkipUe
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $repo 'dist'
$build = Join-Path $repo 'build'

function Invoke-Step([string]$what, [scriptblock]$step) {
  "== $what"
  & $step
  if ($LASTEXITCODE -ne 0) { throw "$what failed ($LASTEXITCODE)" }
}

# Everything but the UE plugin is rebuilt from scratch.
Get-ChildItem $dist -ErrorAction SilentlyContinue | Where-Object { -not ($SkipUe -and $_.Name -eq 'ue') } |
  Remove-Item -Recurse -Force

Invoke-Step 'Maya plug-in (Release)' { cmake --build $build --config Release --target liveUnrealViewport }
Invoke-Step 'Maya module' { cmake --install $build --config Release --prefix $dist }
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
  'The Maya plug-in (maya/LiveUnrealViewport/plug-ins/liveUnrealViewport.mll)',
  'includes xxHash (https://github.com/Cyan4973/xxHash), under the following license:',
  ''
) + (Get-Content (Join-Path $repo 'third_party\xxhash\LICENSE'))
Set-Content -Encoding utf8 (Join-Path $dist 'THIRD_PARTY_NOTICES.txt') $notices

Invoke-Step 'dist check' { python (Join-Path $PSScriptRoot 'check-dist.py') $(if ($WithPdb) { '--with-pdb' }) }
"Package in $dist"
