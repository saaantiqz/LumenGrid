# Waits until X-Plane's Log.txt holds a finished LumenGrid benchmark, then prints its results.
# A benchmark counts as finished once a "SUMMARY,<LastMode>" line follows the last "benchmark started" line.
# Read-only: it only reads Log.txt.
param(
    [Parameter(Mandatory)] [string]$LastMode,
    [string]$XPlaneRoot = 'D:\SteamLibrary\steamapps\common\X-Plane 12',
    [int]$TimeoutMin = 60
)
$log = Join-Path $XPlaneRoot 'Log.txt'
$deadline = (Get-Date).AddMinutes($TimeoutMin)
# Only a benchmark started after this script: X-Plane rewrites Log.txt on each start (new creation time);
# within the same log, the start line must come after the lines that were already there.
$created0 = if (Test-Path $log) { (Get-Item $log).CreationTime } else { [datetime]::MinValue }
$lines0 = if (Test-Path $log) { (Get-Content $log | Measure-Object -Line).Lines } else { 0 }
while ((Get-Date) -lt $deadline) {
    if (Test-Path $log) {
        $fresh = (Get-Item $log).CreationTime -ne $created0
        $start = Select-String $log -Pattern '(roads|stream): benchmark started' | Select-Object -Last 1
        $sum = Select-String $log -Pattern "(roads|stream): SUMMARY,$LastMode" | Select-Object -Last 1
        if ($start -and $sum -and $sum.LineNumber -gt $start.LineNumber -and ($fresh -or $start.LineNumber -gt $lines0)) {
            Select-String $log -Pattern '(roads|stream): (BENCH|SUMMARY|benchmark started|tile \S+ ready|\d+ scenery packs|\d+ objects loaded|objects written|  \S+ lights per band)' |
                Where-Object { $_.LineNumber -ge $start.LineNumber -or $_.Line -match 'objects|per band|ready|scenery packs' } |
                ForEach-Object { $_.Line -replace '^LumenGrid: (roads|stream): ', '' }
            Select-String $log -Pattern 'stream: (ON|OFF),.*radius' | Select-Object -Last 2 | ForEach-Object { $_.Line -replace '^LumenGrid: (roads|stream): ', '' }
            exit 0
        }
    }
    Start-Sleep -Seconds 10
}
"Timed out after $TimeoutMin minutes without a finished benchmark."
exit 1
