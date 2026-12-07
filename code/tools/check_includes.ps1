# Definition of Done check (handoff "Practical rule for reviews"): any #include that is not a
# project header, a C++ standard header, a Windows SDK header or vulkan/vulkan.h fails review.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File check_includes.ps1 <code dir>
# Prints each violation; exit code 1 if there are any.
param([string]$Root)

$allowedAngle = @(
    # C++ standard library and its C headers
    'algorithm','array','atomic','bit','cassert','cfloat','climits','cmath','cstdarg','cstddef','cstdint','cstdio','cstdlib',
    'cstring','ctime','limits','mutex','new','thread','type_traits','utility',
    'float.h','math.h','stddef.h','stdint.h','stdio.h','stdlib.h','string.h','assert.h','limits.h',
    # compiler intrinsics (MSVC / clang, used by the vendored nanohrtf)
    'immintrin.h','intrin.h','arm_neon.h','cpuid.h',
    # Windows SDK
    'windows.h','timeapi.h','Xinput.h','xaudio2.h','dbghelp.h','wincodec.h','avrt.h','shlobj.h','objbase.h','combaseapi.h','shellapi.h',
    # Vulkan
    'vulkan/vulkan.h'
)
$bad = 0
Get-ChildItem -Path $Root -Recurse -Include *.h,*.cpp,*.c | ForEach-Object {
    $file = $_
    $dir = $_.DirectoryName
    $n = 0
    foreach ($line in [IO.File]::ReadAllLines($file.FullName)) {
        $n++
        if ($line -match '^\s*#\s*include\s*<([^>]+)>') {
            if ($allowedAngle -notcontains $Matches[1]) {
                Write-Output ("[includes] {0}:{1}: <{2}> is not allowed (handoff: Vulkan, C++ std and Windows SDK only)" -f $file.FullName, $n, $Matches[1])
                $bad++
            }
        } elseif ($line -match '^\s*#\s*include\s*"([^"]+)"') {
            $inc = $Matches[1]
            if (-not ((Test-Path (Join-Path $Root $inc)) -or (Test-Path (Join-Path $dir $inc)))) {
                Write-Output ("[includes] {0}:{1}: `"{2}`" is not a project file" -f $file.FullName, $n, $inc)
                $bad++
            }
        }
    }
}
if ($bad) { Write-Output "[includes] $bad include(s) break the library rule"; exit 1 }
Write-Output "[includes] ok: only project, C++ standard, Windows SDK and Vulkan headers"
exit 0
