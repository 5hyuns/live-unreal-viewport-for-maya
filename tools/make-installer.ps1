# Builds the one-file installer from the package in dist/ (tools/package.ps1):
#   build/installer/LiveUnrealViewport-Setup.exe
# It holds payload.zip (dist/ with the UE plugin enabled by default, since it
# goes into the engine's plugin folder) and tools/installer/install.ps1,
# packed with Windows' own IExpress. Running it installs the UE plugin and
# the Maya module together (see install.ps1).
#   tools/make-installer.ps1 [-Package]
# -Package runs tools/package.ps1 first. Output stays on this machine.
param([switch]$Package)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $repo 'dist'
$out = Join-Path $repo 'build\installer'
$stage = Join-Path $out 'stage'
$files = Join-Path $out 'files'
$target = Join-Path $out 'LiveUnrealViewport-Setup.exe'

if ($Package) {
  & (Join-Path $PSScriptRoot 'package.ps1')
  if ($LASTEXITCODE -ne 0) { throw "package.ps1 failed ($LASTEXITCODE)" }
}
python (Join-Path $PSScriptRoot 'check-dist.py') $dist
if ($LASTEXITCODE -ne 0) { throw 'dist/ check failed (run tools/package.ps1)' }

Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage, $files | Out-Null
Copy-Item -Recurse (Join-Path $dist '*') $stage

# Engine plugins are off in projects unless their descriptor says otherwise.
$uplugin = Join-Path $stage 'ue\LiveUnrealViewport\LiveUnrealViewport.uplugin'
$text = Get-Content $uplugin -Raw
if ($text -notmatch '"EnabledByDefault"') {
  $text = $text -replace '("IsBetaVersion":\s*\w+,)', "`$1`r`n`t`"EnabledByDefault`": true,"
  if ($text -notmatch '"EnabledByDefault": true') { throw "could not add EnabledByDefault to $uplugin" }
  [IO.File]::WriteAllText($uplugin, $text)
}

Compress-Archive -Path (Join-Path $stage '*') -DestinationPath (Join-Path $files 'payload.zip')
Copy-Item (Join-Path $PSScriptRoot 'installer\install.ps1') $files

$sed = Join-Path $out 'setup.sed'
@"
[Version]
Class=IEXPRESS
SEDVersion=3
[Options]
PackagePurpose=InstallApp
ShowInstallProgramWindow=1
HideExtractAnimation=1
UseLongFileName=1
InsideCompressed=0
CAB_FixedSize=0
CAB_ResvCodeSigning=0
RebootMode=N
InstallPrompt=%InstallPrompt%
DisplayLicense=%DisplayLicense%
FinishMessage=%FinishMessage%
TargetName=%TargetName%
FriendlyName=%FriendlyName%
AppLaunched=%AppLaunched%
PostInstallCmd=%PostInstallCmd%
AdminQuietInstCmd=%AdminQuietInstCmd%
UserQuietInstCmd=%UserQuietInstCmd%
SourceFiles=SourceFiles
[Strings]
InstallPrompt=
DisplayLicense=
FinishMessage=
TargetName=$target
FriendlyName=Live Unreal Viewport Setup
AppLaunched=powershell.exe -NoProfile -ExecutionPolicy Bypass -File install.ps1
PostInstallCmd=<None>
AdminQuietInstCmd=
UserQuietInstCmd=
FILE0="install.ps1"
FILE1="payload.zip"
[SourceFiles]
SourceFiles0=$files\
[SourceFiles0]
%FILE0%=
%FILE1%=
"@ | Set-Content -Encoding ascii $sed

# IExpress takes the SED file name relative to its working folder (a quoted
# full path makes it fail without a message).
$p = Start-Process (Join-Path $env:SystemRoot 'System32\iexpress.exe') -ArgumentList @('/N', '/Q', 'setup.sed') -WorkingDirectory $out -Wait -PassThru
if (-not (Test-Path $target)) { throw "IExpress did not write $target (exit $($p.ExitCode))" }
Remove-Item -Recurse -Force $stage
"Installer: $target ($([math]::Round((Get-Item $target).Length / 1MB, 1)) MB)"
