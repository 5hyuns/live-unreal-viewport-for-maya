# Dot-sourced by the scripts that start Maya's GUI for a check. Maya runs with
# a preferences folder of its own (MAYA_APP_DIR, new for every run), so a check
# never reads or writes the user's Maya preferences; the check fails when the
# user's preferences changed meanwhile anyway.
#
#   $prefsBefore = Enter-MayaSandbox -Root $out -PluginPath $env:LUV_PLUGIN_PATH
#   ... start Maya ...
#   $prefsOk = Exit-MayaSandbox $prefsBefore    # prints FAIL lines when changed
#
# The plug-in's folder goes on MAYA_PLUG_IN_PATH: Maya trusts the plug-ins of
# that folder, so loading by full path asks nothing in a new preferences folder.

function Get-UserMayaPrefs {
  $prefs = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'maya\2026\prefs'
  $state = @{}
  if (Test-Path $prefs) {
    foreach ($f in Get-ChildItem $prefs -Recurse -File) {
      $state[$f.FullName] = (Get-FileHash $f.FullName -Algorithm SHA256).Hash
    }
  }
  return $state
}

function Enter-MayaSandbox([string]$Root, [string]$PluginPath) {
  $dir = Join-Path $Root 'mayaapp'
  if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
  New-Item -ItemType Directory -Force $dir | Out-Null
  $env:MAYA_APP_DIR = $dir
  if ($PluginPath -and (Test-Path $PluginPath)) {
    $env:MAYA_PLUG_IN_PATH = Split-Path -Parent (Resolve-Path $PluginPath).Path
  }
  return Get-UserMayaPrefs
}

function Exit-MayaSandbox($Before) {
  Remove-Item Env:MAYA_APP_DIR, Env:MAYA_PLUG_IN_PATH -ErrorAction SilentlyContinue
  $after = Get-UserMayaPrefs
  $changed = @()
  foreach ($k in $after.Keys) { if ($Before[$k] -ne $after[$k]) { $changed += $k } }
  foreach ($k in $Before.Keys) { if (-not $after.ContainsKey($k)) { $changed += $k } }
  foreach ($k in $changed | Sort-Object) { Write-Host "FAIL  the user's Maya preferences changed: $k" }
  return ($changed.Count -eq 0)
}
