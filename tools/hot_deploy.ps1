# Installs the freshly built LumenGridSpike plugin while X-Plane is running.
# Windows locks a loaded DLL against overwriting but allows renaming it, so the loaded copy is
# renamed to *.old and the new build is copied in. Then in X-Plane: Developer -> Reload Plugins.
# Only touches our own plugin folder.
param(
    [string]$XPlaneRoot = 'D:\SteamLibrary\steamapps\common\X-Plane 12',
    [string]$Build = "$PSScriptRoot\..\build\plugins\LumenGridSpike\win_x64"
)
$ErrorActionPreference = 'Stop'
$built = Get-Item (Join-Path $Build 'LumenGridSpike.xpl')
if (((Get-Date) - $built.LastWriteTime).TotalMinutes -gt 10) { throw "Build output is older than 10 minutes - did the build fail? Not deploying." }
$dst = Join-Path $XPlaneRoot 'Resources\plugins\LumenGridSpike\win_x64'
New-Item -ItemType Directory -Force $dst | Out-Null
foreach ($name in 'LumenGridSpike.xpl', 'LumenGridSpike.pdb') {
    $target = Join-Path $dst $name
    # old renamed copies from earlier reloads are free once X-Plane has let go of them
    Get-ChildItem $dst -Filter "$name.old*" | ForEach-Object { try { Remove-Item $_.FullName -ErrorAction Stop } catch {} }
    if (Test-Path $target) {
        Rename-Item $target ("$name.old" + [DateTime]::Now.ToString('HHmmss'))
    }
    Copy-Item (Join-Path $Build $name) $target
}
Get-ChildItem $dst | Format-Table Name, Length, LastWriteTime -AutoSize
