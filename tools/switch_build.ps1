# Puts one of the saved Windows builds into X-Plane, with X-Plane closed:
#   tools\switch_build.ps1 keep   the locked look (tag look-2.0-keep)
#   tools\switch_build.ps1 new    the same look with fewer lights, fixed around an outside view
#   tools\switch_build.ps1 before the one before that (tag look-2.0-fixed)
# Settings, presets and any other file stay as they are. The saved lights are built again after a switch.
param(
    [Parameter(Mandatory)][ValidateSet('keep', 'new', 'before')][string]$Build,
    [string]$XPlaneRoot = 'D:\SteamLibrary\steamapps\common\X-Plane 12',
    [string]$Saved = 'D:\LightPluginTools'
)
$ErrorActionPreference = 'Stop'
if (Get-Process -Name 'X-Plane*' -ErrorAction SilentlyContinue) { throw 'X-Plane is running: close it first.' }
$from = Join-Path $Saved (@{ keep = 'look-2.0-keep'; new = 'look-2.0-fast'; before = 'look-2.0-fast2' }[$Build])
$to = Join-Path $XPlaneRoot 'Resources\plugins\LumenGrid\win_x64'
foreach ($name in 'LumenGrid.xpl', 'LumenGrid.pdb') { Copy-Item (Join-Path $from $name) (Join-Path $to $name) -Force }
$same = (Get-FileHash (Join-Path $from 'LumenGrid.xpl')).Hash -eq (Get-FileHash (Join-Path $to 'LumenGrid.xpl')).Hash
if (-not $same) { throw 'The installed file is not the saved one.' }
"LumenGrid: the '$Build' build is installed."
