# Runs the Maya plugin tests in Maya's standalone Python.
#   tools/run-maya-tests.ps1 [-Config Release] [-MayaLocation "C:\Program Files\Autodesk\Maya2026"]
# -MayaLocation picks the Maya (2022, 2024 or 2026) and with it the plug-in
# build for that version (tools/maya-version.ps1); fake-ue comes from build\.
param(
  [string]$Config = 'Release',
  [string]$MayaLocation = ''
)
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'maya-version.ps1')
$mayaTarget = Resolve-Maya -MayaLocation $MayaLocation -Repo $repo -Config $Config
"Maya $($mayaTarget.Version): $($mayaTarget.Location)"
$env:LUV_PLUGIN_PATH = $mayaTarget.Plugin
$env:LUV_FAKE_UE = Join-Path $repo "build\shared\tools\$Config\fake-ue.exe"
foreach ($f in @($env:LUV_PLUGIN_PATH, $env:LUV_FAKE_UE)) {
  if (-not (Test-Path $f)) { Write-Error "missing $f (build the $Config configuration first)"; exit 2 }
}
& (Join-Path $mayaTarget.Location 'bin\mayapy.exe') (Join-Path $repo 'maya\liveUnrealViewport\tests\run_tests.py')
exit $LASTEXITCODE
