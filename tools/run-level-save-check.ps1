# Level save check: a UE level actor moved from Maya is saved in UE when
# Maya's scene is saved, in a level saved as one file and in a World
# Partition level with one file per actor, and not when the level file is
# read-only.
#   tools/run-level-save-check.ps1 [-Device VirtualDeviceDx11|VirtualDeviceGLCore] [-Config Release]
# 1. ue/LiveUnrealViewportHost/Scripts/level_save_levels.py builds the scratch
#    levels /Game/LuvScratch/L_SaveFlat and L_SaveOFPA (cubes LuvSaveMoved,
#    LuvSaveStill).
# 2. tools/run-e2e-check.ps1 runs tests/gui/level_save_check.py on each level
#    (Maya moves LuvSaveMoved 40 cm along Maya +Z, saves its scene, saves
#    again, then autosaves after a second move), then once more on
#    L_SaveFlat with its file read-only.
# 3. The same UE script, started again, reads where the cubes are now.
# Passes when: the moved cube is 40 cm along UE +Y (the first move only),
# the other cube has not moved, only the files that hold the moved cube
# changed, Maya reported one package saved per level, the read-only level
# file is untouched and Maya reported why. The scratch levels are deleted
# at the end. Results: build/level-save-check/summary.json.
param(
  [string]$Device = 'VirtualDeviceDx11',
  [string]$Config = 'Release',
  [string]$UnrealLocation = 'C:\Program Files\Epic Games\UE_5.4'
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$out = Join-Path $repo 'build\level-save-check'
New-Item -ItemType Directory -Force $out | Out-Null
$uproject = Join-Path $repo 'ue\LiveUnrealViewportHost\LiveUnrealViewportHost.uproject'
$content = Join-Path $repo 'ue\LiveUnrealViewportHost\Content'
$scratch = @((Join-Path $content 'LuvScratch'), (Join-Path $content '__ExternalActors__\LuvScratch'),
             (Join-Path $content '__ExternalObjects__\LuvScratch'))
$levels = @(@{ Path = '/Game/LuvScratch/L_SaveFlat'; Tag = 'flat' }, @{ Path = '/Game/LuvScratch/L_SaveOFPA'; Tag = 'ofpa' })

function Invoke-LevelScript([string]$mode, [string]$json) {
  $env:LUV_SAVE_MODE = $mode
  $env:LUV_SAVE_OUT = $json
  $script = Join-Path $repo 'ue\LiveUnrealViewportHost\Scripts\level_save_levels.py'
  $p = Start-Process -FilePath (Join-Path $UnrealLocation 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe') `
    -ArgumentList @("`"$uproject`"", '-nullrhi', '-unattended', '-nosplash', "-ExecutePythonScript=`"$script`"",
                    "-abslog=`"$(Join-Path $out "$mode.log")`"") -PassThru -WindowStyle Hidden
  if (-not $p.WaitForExit(600000)) { Stop-Process -Id $p.Id -Force; throw "UE ($mode) did not finish" }
  if (-not (Test-Path $json)) { throw "UE ($mode) wrote no $json" }
  Get-Content $json -Raw | ConvertFrom-Json
}

function Get-FileState($made) {
  $state = @{}
  foreach ($level in $made.PSObject.Properties) {
    $files = @($level.Value.PSObject.Properties | ForEach-Object { $_.Value.file })
    $files += Join-Path $content (($level.Name -replace '^/Game/', '') + '.umap')
    foreach ($f in ($files | Sort-Object -Unique)) { $state[$f] = (Get-FileHash $f -Algorithm SHA256).Hash }
  }
  $state
}

# An editor that was just stopped may hold its files for a moment.
function Remove-Scratch {
  foreach ($d in $scratch) {
    for ($try = 1; Test-Path $d; $try++) {
      try { Remove-Item -Recurse -Force $d -ErrorAction Stop }
      catch { if ($try -ge 10) { throw }; Start-Sleep -Seconds 2 }
    }
  }
}

$summary = [ordered]@{ device = $Device; checks = @() }
function Add-Check([string]$name, [bool]$ok, $detail) {
  $summary.checks += [ordered]@{ name = $name; ok = $ok; detail = $detail }
  Write-Output ('{0,-44} {1}  {2}' -f $name, $(if ($ok) { 'PASS' } else { 'FAIL' }), ($detail | ConvertTo-Json -Compress -Depth 5))
}

function Get-MayaResult([string]$tag) {
  $file = Join-Path $repo "build\e2e-check\level_save_check-$Device-$tag\result.json"
  if (Test-Path $file) { Get-Content $file -Raw | ConvertFrom-Json } else { $null }
}

function Get-Step($result, [string]$name) { $result.steps | Where-Object { $_.name -eq $name } | Select-Object -First 1 }

try {
  Remove-Scratch
  $made = Invoke-LevelScript 'make' (Join-Path $out 'made.json')
  $before = Get-FileState $made

  foreach ($level in $levels) {
    & (Join-Path $PSScriptRoot 'run-e2e-check.ps1') -Device $Device -Config $Config -Script level_save_check.py `
      -Level $level.Path -Tag $level.Tag | Out-Null
  }
  $after = Get-FileState $made
  $read = Invoke-LevelScript 'read' (Join-Path $out 'read.json')

  foreach ($level in $levels) {
    $path = $level.Path
    $r = Get-MayaResult $level.Tag
    Add-Check "$($level.Tag): Maya listed both cubes" ($r -and $r.list.ok) $(if ($r) { $r.list } else { 'no result.json' })
    if (-not $r) { continue }
    $off, $nothing, $moved, $again, $auto = 'off', 'nothing', 'moved', 'again', 'autosave' | ForEach-Object { Get-Step $r $_ }
    Add-Check "$($level.Tag): option off asks nothing" ($off -and -not $off.lines -and -not $off.pending) $off
    Add-Check "$($level.Tag): nothing moved saves nothing" ($nothing -and -not $nothing.lines -and -not $nothing.pending) $nothing
    $one = $moved -and -not $moved.pending -and @($moved.lines).Count -eq 1 -and $moved.lines[0] -match 'saved in UE \(1 package,'
    Add-Check "$($level.Tag): moved cube saved (1 package)" $one $moved
    Add-Check "$($level.Tag): second save saves nothing" ($again -and -not $again.lines -and -not $again.pending) $again
    Add-Check "$($level.Tag): autosave asks nothing" ($auto -and -not $auto.lines -and -not $auto.pending -and @($r.autosaveFiles).Count -gt 0) $auto
    Add-Check "$($level.Tag): Maya save ms (off, nothing, moved)" $true @($off.saveMs, $nothing.saveMs, $moved.saveMs)

    $m0 = $made.$path.LuvSaveMoved; $m1 = $read.$path.LuvSaveMoved
    $s0 = $made.$path.LuvSaveStill; $s1 = $read.$path.LuvSaveStill
    $dy = $m1.location[1] - $m0.location[1]
    $okMove = [math]::Abs($m1.location[0] - $m0.location[0]) -lt 0.01 -and [math]::Abs($dy - 40) -lt 0.01 -and
              [math]::Abs($m1.location[2] - $m0.location[2]) -lt 0.01
    Add-Check "$($level.Tag): moved cube 40 cm along UE +Y after restart" $okMove @{ made = $m0.location; read = $m1.location }
    $okStill = (Compare-Object $s0.location $s1.location) -eq $null
    Add-Check "$($level.Tag): other cube where it was" $okStill @{ made = $s0.location; read = $s1.location }
    $changed = @($before.Keys | Where-Object { $before[$_] -ne $after[$_] } | ForEach-Object { $_.Substring($content.Length + 1) } |
                 Where-Object { $_ -like ("*" + ($path -replace '^/Game/', '' -replace '/', '\')) + "*" -or $_ -like "*$($path.Split('/')[-1])*" })
    $want = if ($m0.external) { @($m0.file.Substring($content.Length + 1)) } else { @(($path -replace '^/Game/', '' -replace '/', '\') + '.umap') }
    $okFiles = (Compare-Object @($changed) $want) -eq $null
    Add-Check "$($level.Tag): only the moved cube's file changed" $okFiles @{ changed = $changed; expected = $want }
  }

  # Read-only level file: UE does not save it and Maya says why.
  $flat = Join-Path $content 'LuvScratch\L_SaveFlat.umap'
  $hash = (Get-FileHash $flat -Algorithm SHA256).Hash
  Set-ItemProperty $flat -Name IsReadOnly -Value $true
  try {
    & (Join-Path $PSScriptRoot 'run-e2e-check.ps1') -Device $Device -Config $Config -Script level_save_check.py `
      -Level '/Game/LuvScratch/L_SaveFlat' -Tag readonly | Out-Null
  } finally { Set-ItemProperty $flat -Name IsReadOnly -Value $false }
  $r = Get-MayaResult 'readonly'
  $moved = if ($r) { Get-Step $r 'moved' } else { $null }
  $okWarn = $moved -and -not $moved.pending -and (@($moved.lines) -match 'read-only').Count -ge 1
  Add-Check 'readonly: Maya says the file is read-only' $okWarn $moved
  Add-Check 'readonly: level file untouched' ((Get-FileHash $flat -Algorithm SHA256).Hash -eq $hash) $flat
}
finally {
  Remove-Item Env:LUV_SAVE_MODE, Env:LUV_SAVE_OUT -ErrorAction SilentlyContinue
  Remove-Scratch
}
$summary.ok = -not ($summary.checks | Where-Object { -not $_.ok })
$summary | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $out 'summary.json') -Encoding utf8
Write-Output $(if ($summary.ok) { 'level save check PASS' } else { 'level save check FAIL' })
if (-not $summary.ok) { exit 1 }
