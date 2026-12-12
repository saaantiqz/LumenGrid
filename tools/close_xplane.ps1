# Asks a running X-Plane to close (like clicking the window's X), so a newly installed plugin build
# loads on the next start. Waits up to 2 minutes for it to exit. Never force-kills.
$p = Get-Process X-Plane -ErrorAction SilentlyContinue
if (-not $p) { 'X-Plane is not running.'; exit 0 }
foreach ($x in $p) { [void]$x.CloseMainWindow() }
$p | Wait-Process -Timeout 120 -ErrorAction SilentlyContinue
if (-not (Get-Process X-Plane -ErrorAction SilentlyContinue)) { 'X-Plane closed.'; exit 0 }
'X-Plane is still open (it may be showing a dialog). Please close it yourself.'
exit 1
