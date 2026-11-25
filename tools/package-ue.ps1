# Builds the UE plugin as a package for UE 5.4 / Win64 into dist/ue/LiveUnrealViewport.
#   tools/package-ue.ps1 [-UnrealLocation 'C:\Program Files\Epic Games\UE_5.4']
# The plugin is staged in build/ue-stage first (sources, config, its own content;
# no binaries) with a copy of shared/protocol/*.h in Source/ThirdParty/LuvShared,
# because UE's BuildPlugin builds a copy of the plugin outside this repository.
# Output stays on this machine; it is never published.
param(
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$source = Join-Path $repo 'ue\LiveUnrealViewportHost\Plugins\LiveUnrealViewport'
$stage = Join-Path $repo 'build\ue-stage\LiveUnrealViewport'
$out = Join-Path $repo 'dist\ue\LiveUnrealViewport'
$log = Join-Path $repo 'build\ue-package.log'

Remove-Item -Recurse -Force $stage, $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item (Join-Path $source 'LiveUnrealViewport.uplugin') $stage
foreach ($dir in @('Source', 'Shaders', 'Content', 'Config', 'Resources')) {
  $from = Join-Path $source $dir
  if (Test-Path $from) { Copy-Item -Recurse $from (Join-Path $stage $dir) }
}
# Automation tests and the actor only they use stay out of the package.
Get-ChildItem -Recurse -Directory (Join-Path $stage 'Source') -Filter 'Tests' | Remove-Item -Recurse -Force
Get-ChildItem -Recurse -File (Join-Path $stage 'Source') -Filter 'LuvTimeTestActor.*' | Remove-Item -Force
$shared = Join-Path $stage 'Source\ThirdParty\LuvShared'
New-Item -ItemType Directory -Force $shared | Out-Null
Copy-Item (Join-Path $repo 'shared\protocol\*.h') $shared

& (Join-Path $UnrealLocation 'Engine\Build\BatchFiles\RunUAT.bat') BuildPlugin `
  "-Plugin=$(Join-Path $stage 'LiveUnrealViewport.uplugin')" "-Package=$out" -TargetPlatforms=Win64 -Rocket *> $log
if ($LASTEXITCODE -ne 0) {
  Select-String -Path $log -Pattern 'error' | Select-Object -First 10 | ForEach-Object { $_.Line }
  throw "BuildPlugin failed ($LASTEXITCODE), see $log"
}
# BuildPlugin leaves its build project next to the package.
Remove-Item -Recurse -Force (Join-Path $out 'HostProject') -ErrorAction SilentlyContinue
"UE plugin packaged in $out"
