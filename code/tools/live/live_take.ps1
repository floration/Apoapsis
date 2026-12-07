# Live level editing, reviewer side: waits for a batch of game screenshots (play_live.bat writes
# one per second to live\shots), moves the newest $Count into live\review\batch_<time> and deletes
# every older shot, then prints the batch with each shot's pose. The reviewer (Claude) reads the
# images, appends notes to live\notes.md, deletes the batch folder and applies level edits with
# live_edit.ps1.
#
#   powershell -ExecutionPolicy Bypass -File code\tools\live\live_take.ps1 [-Count 10] [-WaitSeconds 90]
#
# Exit code 0 = batch ready, 2 = timed out (the game is probably closed: live\player.txt is gone).

param([int]$Count = 10, [int]$WaitSeconds = 90)

$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$shots = Join-Path $root "live\shots"
$player = Join-Path $root "live\player.txt"
$deadline = (Get-Date).AddSeconds($WaitSeconds)

while ($true) {
    $files = @(Get-ChildItem $shots -Filter "shot_*.jpg" -ErrorAction SilentlyContinue | Sort-Object Name)
    if ($files.Count -ge $Count) { break }
    if ((Get-Date) -gt $deadline) {
        $running = Test-Path $player
        Write-Output "TIMEOUT: $($files.Count) shot(s) waiting; game running: $running"
        exit 2
    }
    Start-Sleep -Milliseconds 500
}

$batch = Join-Path $root ("live\review\batch_" + (Get-Date -Format "HHmmss"))
New-Item -ItemType Directory -Force $batch | Out-Null
$newest = $files | Select-Object -Last $Count
$older = $files | Select-Object -First ($files.Count - $Count)
foreach ($f in $older) {
    Remove-Item $f.FullName -ErrorAction SilentlyContinue
    Remove-Item ([IO.Path]::ChangeExtension($f.FullName, ".txt")) -ErrorAction SilentlyContinue
}
Write-Output "BATCH $batch ($($newest.Count) shots; $($older.Count) older shot(s) deleted unread)"
foreach ($f in $newest) {
    $txt = [IO.Path]::ChangeExtension($f.FullName, ".txt")
    Move-Item $f.FullName $batch
    $pose = ""
    if (Test-Path $txt) {
        $lines = Get-Content $txt
        $pose = ($lines | Where-Object { $_ -match '^(pos|look|up|vel) ' }) -join " | "
        Move-Item $txt $batch
    }
    Write-Output "$(Join-Path $batch $f.Name)  $pose"
}
