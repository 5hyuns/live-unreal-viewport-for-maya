# Runs the Maya plugin tests in Maya's standalone Python.
#   tools/run-maya-tests.ps1 [-Config Release] [-MayaLocation "C:\Program Files\Autodesk\Maya2026"]
param(
  [string]$Config = 'Release',
  [string]$MayaLocation = 'C:\Program Files\Autodesk\Maya2026'
)
$repo = Split-Path -Parent $PSScriptRoot
$env:LUV_PLUGIN_PATH = Join-Path $repo "build\maya\liveUnrealViewport\$Config\liveUnrealViewport.mll"
$env:LUV_FAKE_UE = Join-Path $repo "build\shared\tools\$Config\fake-ue.exe"
foreach ($f in @($env:LUV_PLUGIN_PATH, $env:LUV_FAKE_UE)) {
  if (-not (Test-Path $f)) { Write-Error "missing $f (build the $Config configuration first)"; exit 2 }
}
& (Join-Path $MayaLocation 'bin\mayapy.exe') (Join-Path $repo 'maya\liveUnrealViewport\tests\run_tests.py')
exit $LASTEXITCODE
