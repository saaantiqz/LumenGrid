# Waits until X-Plane's Log.txt holds a finished LumenGrid benchmark suite, then prints its result lines.
# Read-only: it only reads Log.txt (and X-Plane's screenshot folder names).
param(
    [string]$XPlaneRoot = 'D:\SteamLibrary\steamapps\common\X-Plane 12',
    [int]$TimeoutMin = 240
)
$log = Join-Path $XPlaneRoot 'Log.txt'
$deadline = (Get-Date).AddMinutes($TimeoutMin)
$created0 = if (Test-Path $log) { (Get-Item $log).CreationTime } else { [datetime]::MinValue }
$lines0 = if (Test-Path $log) { (Get-Content $log | Measure-Object -Line).Lines } else { 0 }
while ((Get-Date) -lt $deadline) {
    if (Test-Path $log) {
        $fresh = (Get-Item $log).CreationTime -ne $created0
        $start = Select-String $log -Pattern 'stream: SUITE started' | Select-Object -Last 1
        $end = Select-String $log -Pattern 'stream: SUITE finished' | Select-Object -Last 1
        if ($start -and $end -and $end.LineNumber -gt $start.LineNumber -and ($fresh -or $start.LineNumber -gt $lines0)) {
            Select-String $log -Pattern 'stream: (SUITE|all lights loaded|preload at)' |
                Where-Object { $_.LineNumber -ge $start.LineNumber -or $_.Line -match 'all lights loaded|preload at' } |
                ForEach-Object { $_.Line -replace '^LumenGrid: stream: ', '' }
            Select-String $log -Pattern 'stream: plugin time per frame' | Select-Object -Last 1 | ForEach-Object { $_.Line -replace '^LumenGrid: stream: ', '' }
            exit 0
        }
    }
    Start-Sleep -Seconds 15
}
"Timed out after $TimeoutMin minutes without a finished suite."
exit 1
