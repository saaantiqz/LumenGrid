# Copies the LumenGrid street-lamp hiding pack into X-Plane's Custom Scenery folder (a new folder of our own;
# nothing of X-Plane's is edited). X-Plane adds a new pack to scenery_packs.ini by itself on its next start.
# -Remove deletes the pack again, which gives X-Plane's own street lamps back.
param([switch]$Remove, [string]$XPlane = 'D:\SteamLibrary\steamapps\common\X-Plane 12')
$name = 'LumenGrid_hide_default_streetlights'
$dst = Join-Path $XPlane "Custom Scenery\$name"
if ($Remove) {
    if (Test-Path $dst) { Remove-Item $dst -Recurse -Confirm:$false; "Removed $dst" } else { "Not installed." }
    return
}
$src = Join-Path $PSScriptRoot "..\scenery\$name"
New-Item -ItemType Directory -Force $dst | Out-Null
Copy-Item "$src\*" $dst -Force
"Installed $dst ($((Select-String "$dst\library.txt" -Pattern '^EXPORT').Count) lamp objects hidden)."
