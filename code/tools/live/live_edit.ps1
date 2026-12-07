# Live level editing: applies an edit batch (see code\tools\blender\live_apply.py for the format
# and the safety rules) to assets_src\levels\<Level>.glb in headless Blender. The running game
# re-bakes and reloads the level by itself.
#
#   powershell -ExecutionPolicy Bypass -File code\tools\live\live_edit.ps1 -Ops live\ops.json [-Level garden]
#   powershell -ExecutionPolicy Bypass -File code\tools\live\live_edit.ps1 -Ops describe     (writes live\level_objects.txt)
#   powershell -ExecutionPolicy Bypass -File code\tools\live\live_edit.ps1 -Ops undo         (restores the previous version)

param([Parameter(Mandatory = $true)][string]$Ops, [string]$Level = "garden")

$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$blender = "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe"
if (-not (Test-Path $blender)) {
    $found = Get-ChildItem "C:\Program Files\Blender Foundation" -Filter blender.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { $blender = $found.FullName } else { Write-Output "Blender not found"; exit 1 }
}
$glb = Join-Path $root "assets_src\levels\$Level.glb"
$live = Join-Path $root "live"
if ($Ops -ne "describe" -and $Ops -ne "undo") { $Ops = (Resolve-Path $Ops).Path }
$script = Join-Path $root "code\tools\blender\live_apply.py"
& $blender -b --factory-startup --python $script -- $glb $Ops $live 2>&1 |
    Where-Object { $_ -match 'LIVE_RESULT|described|Error|Traceback|File "' } | ForEach-Object { "$_" }
