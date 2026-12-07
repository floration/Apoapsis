@echo off
rem Live level editing: like play.bat, but the game saves a screenshot of its own window every
rem second to liveshots (plus the player pose) for Claude to review and edit the level from.
setlocal
set "ROOT=%~dp0"
set "EXE="
for /f "delims=" %%f in ('powershell -NoProfile -Command "(Get-ChildItem '%ROOT%build\debug\apoapsis.exe','%ROOT%build\release\apoapsis.exe' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName"') do set "EXE=%%f"
if not defined EXE (
    echo No build found. Run build.bat first.
    pause
    exit /b 1
)
start "" "%EXE%" --live
