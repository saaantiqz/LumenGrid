# Shows how far the LumenGrid benchmark suite is, from X-Plane's Log.txt (read only).
param([string]$Log = "D:\SteamLibrary\steamapps\common\X-Plane 12\Log.txt", [switch]$Watch)
do {
    $lines = Get-Content -LiteralPath $Log -ErrorAction SilentlyContinue
    $start = ($lines | Select-String "SUITE started (\d{4}-\d\d-\d\d \d\d:\d\d)" | Select-Object -Last 1)
    if (-not $start) { "No suite running yet." }
    else {
        $after = $lines[($start.LineNumber)..($lines.Count - 1)]
        $t0 = [datetime]::ParseExact($start.Matches[0].Groups[1].Value, "yyyy-MM-dd HH:mm", $null)
        $done = @($after | Select-String "LumenGrid: stream: SUITE,").Count
        $total = 16  # 5 scenes x 3 variants + LA from the cache
        $scene = ($after | Select-String "SUITE scene (\d+)/(\d+) (\S+):" | Select-Object -Last 1)
        $el = (Get-Date) - $t0
        if ($after | Select-String "SUITE finished|SUITE stopped") { "Suite finished after {0:N0} min." -f $el.TotalMinutes; break }
        $where = if ($scene) { "scene $($scene.Matches[0].Groups[1].Value)/6 ($($scene.Matches[0].Groups[3].Value))" } else { "starting" }
        if ($done -gt 0) {
            $left = $el.TotalMinutes / $done * ($total - $done)
            "{0}: {1}/{2} parts done, {3:N0} min so far, about {4:N0} min left" -f $where, $done, $total, $el.TotalMinutes, $left
        } else { "{0}: {1:N0} min so far, about 50 min in total" -f $where, $el.TotalMinutes }
    }
    if ($Watch) { Start-Sleep 30 }
} while ($Watch)
