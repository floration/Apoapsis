@echo off
rem Launches whichever of build\debug or build\release was built most recently.
setlocal
set "ROOT=%~dp0"
set "EXE="
for /f "delims=" %%f in ('powershell -NoProfile -Command "(Get-ChildItem '%ROOT%build\debug\apoapsis.exe','%ROOT%build\release\apoapsis.exe' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName"') do set "EXE=%%f"
if not defined EXE (
    echo No build found. Run build.bat first.
    pause
    exit /b 1
)
start "" "%EXE%"
