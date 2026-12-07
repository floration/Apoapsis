# Builds one generated level end to end, with every launch pad tuned by the game's own movement
# code and the result checked:
#   1. code\tools\blender\make_<Name>_level.py -> assets_src\levels\<Name>.glb (+ tuning\<Name>.pads.txt)
#   2. bake.exe -> assets\levels\<Name>.pak
#   3. level_sim autotune -> tuning\<Name>.tuned.txt   (skipped with -NoTune)
#   4. generate + bake again (the pads now use the tuned launches)
#   5. level_sim check: spawn settles, every pad lands, every checkpoint stands
#
#   powershell -ExecutionPolicy Bypass -File code\tools\live\build_level.ps1 -Name garden2 [-NoTune]
# Needs build\release\bake.exe and level_sim.exe (build.bat release assets). Exit code 0 = clean.

param([Parameter(Mandatory = $true)][string]$Name, [switch]$NoTune)

$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$blender = "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe"
$gen = Join-Path $root "code\tools\blender\make_$($Name)_level.py"
if (-not (Test-Path $gen)) { $gen = Join-Path $root "code\tools\blender\make_world_levels.py" }  # Worlds 2-5, finale, bosses
$glb = Join-Path $root "assets_src\levels\$Name.glb"
$pak = Join-Path $root "assets\levels\$Name.pak"
$bake = Join-Path $root "build\release\bake.exe"
$sim = Join-Path $root "build\release\level_sim.exe"
$tuning = Join-Path $root "code\tools\blender\tuning"

function Generate {
    $out = & $blender -b --factory-startup --python $gen -- $glb 2>&1
    $out | Where-Object { $_ -match '^exported|Error|Traceback|File "' } | ForEach-Object { "  $_" }
    if (-not ($out -match '^exported')) { throw "generator failed" }
    # Bake just this level (from its own temp folder), so several levels can build in parallel.
    $one = Join-Path $env:TEMP "apo_bake_$Name"
    New-Item -ItemType Directory -Force $one | Out-Null
    Copy-Item -Force $glb $one
    Copy-Item -Force (Join-Path $root "assets_src\levels\levels.txt") $one  # warps resolve level names against it
    & $bake $one (Join-Path $root "assets\levels") | Where-Object { $_ -match $Name } | ForEach-Object { "  $_" }
}

Write-Output "[$Name] generate + bake"
Generate
if (-not $NoTune) {
    Write-Output "[$Name] autotune pads"
    & $sim $pak autotune (Join-Path $tuning "$Name.pads.txt") (Join-Path $tuning "$Name.tuned.txt") | Where-Object { $_ -match '^autotune' } | ForEach-Object { "  $_" }
    Write-Output "[$Name] regenerate with tuned pads"
    Generate
}
Write-Output "[$Name] check"
$check = & $sim $pak
$check | Where-Object { $_ -notmatch '^field ' } | ForEach-Object { "  $_" }
exit $LASTEXITCODE
