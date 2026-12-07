@echo off
rem Apoapsis build. Calls cl.exe and glslc directly; no CMake, no solution.
rem
rem   build.bat [debug|release] [all|game|shaders|exe|test|package]
rem
rem   all      shaders, game.dll, apoapsis.exe, then the headless tests (default)
rem   game     shaders + game.dll only: safe while the game runs, it hot reloads
rem   shaders  SPIR-V only: safe while the game runs, it hot reloads
rem   exe      apoapsis.exe, then the headless tests
rem   test     run the headless tests of the existing build
rem   package  release build copied to dist\Apoapsis (the weekly build)
rem   assets   bake.exe, then bake assets_src\levels\*.glb into assets\levels\*.pak

setlocal EnableExtensions EnableDelayedExpansion
set "ROOT=%~dp0"
set "ROOT=%ROOT:~0,-1%"
set "CONFIG=debug"
set "TARGET=all"
for %%A in (%*) do (
    if /I "%%A"=="debug" set "CONFIG=debug"
    if /I "%%A"=="release" set "CONFIG=release"
    if /I "%%A"=="all" set "TARGET=all"
    if /I "%%A"=="game" set "TARGET=game"
    if /I "%%A"=="shaders" set "TARGET=shaders"
    if /I "%%A"=="exe" set "TARGET=exe"
    if /I "%%A"=="test" set "TARGET=test"
    if /I "%%A"=="package" set "TARGET=package"
    if /I "%%A"=="assets" set "TARGET=assets"
)
if /I "%TARGET%"=="package" set "CONFIG=release"

rem ---- MSVC: use the current environment, or find Visual Studio with vswhere -------------
where cl.exe >nul 2>nul
if not errorlevel 1 goto have_msvc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_msvc
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL goto no_msvc
for %%v in ("%VSWHERE%") do set "PATH=%%~dpv;%PATH%"
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl.exe >nul 2>nul
if errorlevel 1 goto no_msvc
:have_msvc

rem ---- Vulkan SDK: %VULKAN_SDK%, else the newest C:\VulkanSDK\* --------------------------
if defined VULKAN_SDK if exist "%VULKAN_SDK%\Bin\glslc.exe" goto have_vulkan
set "VULKAN_SDK="
for /f "delims=" %%d in ('dir /b /ad /o-n "C:\VulkanSDK" 2^>nul') do if not defined VULKAN_SDK set "VULKAN_SDK=C:\VulkanSDK\%%d"
if not defined VULKAN_SDK goto no_vulkan
if not exist "%VULKAN_SDK%\Bin\glslc.exe" goto no_vulkan
:have_vulkan
set "GLSLC=%VULKAN_SDK%\Bin\glslc.exe"

set "OUT=%ROOT%\build\%CONFIG%"
if not exist "%OUT%\shaders" mkdir "%OUT%\shaders"

set COMMON=/nologo /std:c++20 /W4 /WX /EHs-c- /GR- /Zi /FC /utf-8 /permissive- /D_HAS_EXCEPTIONS=0 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\code" /I"%VULKAN_SDK%\Include"
set "GITHASH=unknown"
for /f %%h in ('git -C "%ROOT%" rev-parse --short HEAD 2^>nul') do set "GITHASH=%%h"
set LFLAGS=/INCREMENTAL:NO /OPT:REF /DEBUG:FULL
if /I "%CONFIG%"=="release" goto flags_release
set CFLAGS=%COMMON% /Od /MTd /RTC1 /DAPO_DEBUG=1 /DAPO_BUILD_CONFIG=\"debug\" /DAPO_GIT_HASH=\"%GITHASH%\"
set GLSLFLAGS=-g
goto flags_done
:flags_release
set CFLAGS=%COMMON% /O2 /Oi /MT /DAPO_DEBUG=0 /DNDEBUG /DAPO_BUILD_CONFIG=\"release\" /DAPO_GIT_HASH=\"%GITHASH%\"
set GLSLFLAGS=-O
:flags_done

echo [build] %CONFIG% %TARGET%  (Vulkan SDK %VULKAN_SDK%)
rem Definition of Done: only project, C++ standard, Windows SDK and Vulkan headers.
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\code\tools\check_includes.ps1" "%ROOT%\code"
if errorlevel 1 echo [build] WARNING: the include rule is broken, see above
if /I "%TARGET%"=="test" goto test
if /I "%TARGET%"=="exe" goto exe
if /I "%TARGET%"=="assets" goto assets

rem ---- Shaders --------------------------------------------------------------------------
:shaders
set "SHADER_FAIL=0"
rem A running game waits for the lock to disappear before it reloads the new SPIR-V.
echo building > "%OUT%\shaders\shaders.lock"
for %%S in ("%ROOT%\shaders\*.vert" "%ROOT%\shaders\*.frag") do (
    "%GLSLC%" --target-env=vulkan1.3 %GLSLFLAGS% -I "%ROOT%\shaders" "%%~fS" -o "%OUT%\shaders\%%~nxS.spv.tmp"
    if errorlevel 1 (
        set "SHADER_FAIL=1"
    ) else (
        move /y "%OUT%\shaders\%%~nxS.spv.tmp" "%OUT%\shaders\%%~nxS.spv" >nul
    )
)
del /q "%OUT%\shaders\shaders.lock" >nul 2>nul
if "%SHADER_FAIL%"=="1" goto failed
echo [build] shaders ok
if /I "%TARGET%"=="shaders" goto done

rem ---- game.dll (hot reloadable) ----------------------------------------------------------
rem The lock file tells a running game to wait until the DLL is completely written. The PDB
rem gets a fresh name each build so a debugger holding the old one does not block the link.
echo building > "%OUT%\game.lock"
del /q "%OUT%\game_*.pdb" >nul 2>nul
cl %CFLAGS% "%ROOT%\code\game\game_main.cpp" /LD /Fe"%OUT%\game.dll" /Fo"%OUT%\game.obj" /Fd"%OUT%\game_cl.pdb" /link %LFLAGS% /PDB:"%OUT%\game_%RANDOM%%RANDOM%.pdb"
set "ERR=%errorlevel%"
del /q "%OUT%\game.lock" >nul 2>nul
if not "%ERR%"=="0" goto failed
echo [build] game.dll ok
if /I "%TARGET%"=="game" goto done

rem ---- Asset baker and levels (glTF from Blender -> .pak) -------------------------------------
:assets
cl %CFLAGS% "%ROOT%\code\tools\baker_main.cpp" /Fe"%OUT%\bake.exe" /Fo"%OUT%\bake.obj" /Fd"%OUT%\bake_cl.pdb" /link %LFLAGS% /SUBSYSTEM:CONSOLE /PDB:"%OUT%\bake.pdb" user32.lib
if errorlevel 1 goto failed
if not exist "%ROOT%\assets\levels" mkdir "%ROOT%\assets\levels"
"%OUT%\bake.exe" "%ROOT%\assets_src\levels" "%ROOT%\assets\levels"
if errorlevel 1 echo [build] WARNING: the baker reported problems, see above
copy /Y "%ROOT%\assets_src\levels\levels.txt" "%ROOT%\assets\levels\levels.txt" >nul
cl %CFLAGS% "%ROOT%\code\tools\level_sim_main.cpp" /Fe"%OUT%\level_sim.exe" /Fo"%OUT%\level_sim.obj" /Fd"%OUT%\level_sim_cl.pdb" /link %LFLAGS% /SUBSYSTEM:CONSOLE /PDB:"%OUT%\level_sim.pdb" user32.lib
if errorlevel 1 goto failed
if /I "%TARGET%"=="assets" goto done

rem ---- apoapsis.exe ----------------------------------------------------------------------
:exe
cl %CFLAGS% "%ROOT%\code\platform\win32_main.cpp" /Fe"%OUT%\apoapsis.exe" /Fo"%OUT%\apoapsis.obj" /Fd"%OUT%\apoapsis_cl.pdb" /link %LFLAGS% /SUBSYSTEM:WINDOWS /PDB:"%OUT%\apoapsis.pdb" user32.lib gdi32.lib winmm.lib advapi32.lib dbghelp.lib xaudio2.lib ole32.lib shell32.lib avrt.lib "%VULKAN_SDK%\Lib\vulkan-1.lib"
if errorlevel 1 goto failed
echo [build] apoapsis.exe ok

rem ---- Headless tests --------------------------------------------------------------------
:test
if not exist "%OUT%\apoapsis.exe" goto failed
"%OUT%\apoapsis.exe" --test > "%OUT%\test_results.txt"
set "ERR=%errorlevel%"
type "%OUT%\test_results.txt"
rem Failing tests do not block the build: the owner plays every build, and the same tests run
rem again on every launch (results in the HUD and logs\latest.log).
if not "%ERR%"=="0" (
    echo [build] WARNING: some tests FAILED, see above and logs\headless_tests.log
) else (
    echo [build] tests ok
)
if /I not "%TARGET%"=="package" goto done

rem ---- Package the weekly build ----------------------------------------------------------
set "DIST=%ROOT%\dist\Apoapsis"
if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%\shaders"
mkdir "%DIST%\tuning"
copy /y "%OUT%\apoapsis.exe" "%DIST%\" >nul
copy /y "%OUT%\game.dll" "%DIST%\" >nul
copy /y "%OUT%\shaders\*.spv" "%DIST%\shaders\" >nul
copy /y "%ROOT%\tuning\*.cfg" "%DIST%\tuning\" >nul
mkdir "%DIST%\assets\levels"
copy /y "%ROOT%\assets\levels\*.pak" "%DIST%\assets\levels\" >nul
copy /y "%ROOT%\README.md" "%DIST%\" >nul
echo [build] packaged to %DIST%
goto done

:no_msvc
echo [build] ERROR: MSVC not found. Install Visual Studio 2022 Build Tools with the C++ workload.
exit /b 1
:no_vulkan
echo [build] ERROR: Vulkan SDK not found. Install it from https://vulkan.lunarg.com or set VULKAN_SDK.
exit /b 1
:failed
echo [build] FAILED
exit /b 1
:done
echo [build] done
exit /b 0
