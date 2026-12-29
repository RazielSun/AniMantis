<#
.SYNOPSIS
  Packaged-game check: package a host project, run it on one graph with a crowd and the watch log, and
  assert on the log. Development configuration (the launch options are compiled out of Shipping).

.EXAMPLE
  .\animantis_package_check.ps1 -Project C:\Projects\MyGame\MyGame.uproject -Engine C:\UE_5.8 `
    -Graph /Game/AniMantis/Graphs/GA_pkg_features.GA_pkg_features `
    -Layer Arms=/Game/AniMantis/Graphs/GA_pkg_upper_b.GA_pkg_upper_b -ExpectLayer Arms=pkg_upper_b

  Passes when: the game runs -Seconds without an assertion, ensure or fatal error; every watch line counts the player
  plus the crowd as active instances; with -Layer, the last watch line shows -ExpectLayer on all of them; with
  -ExpectMatch, a motion matching clip name that must appear.
#>
param(
	[Parameter(Mandatory)] [string] $Project,
	[Parameter(Mandatory)] [string] $Engine,
	[Parameter(Mandatory)] [string] $Graph,
	[string] $Layer = '',
	[string] $ExpectLayer = '',
	[string] $ExpectMatch = '',
	[int] $Crowd = 16,
	[int] $Seconds = 25,
	[string] $Archive = '',
	[switch] $SkipPackage
)
$ErrorActionPreference = 'Stop'
$Name = [IO.Path]::GetFileNameWithoutExtension($Project)
if (-not $Archive) { $Archive = Join-Path $env:TEMP "animantis_pkg_$Name" }
$Log = Join-Path $env:TEMP "animantis_pkg_$Name.log"

if (-not $SkipPackage) {
	$Uat = Join-Path $Engine 'Engine\Build\BatchFiles\RunUAT.bat'
	& $Uat BuildCookRun "-project=$Project" -platform=Win64 -clientconfig=Development -build -cook -stage -pak -archive "-archivedirectory=$Archive" -nop4 -utf8output -unattended -nocompileeditor -skipbuildeditor | Out-File (Join-Path $env:TEMP "animantis_bcr_$Name.log")
	if ($LASTEXITCODE -ne 0) { Write-Output "FAIL package (BuildCookRun exit $LASTEXITCODE, log $env:TEMP\animantis_bcr_$Name.log)"; exit 1 }
}
# The game binary itself: the archive root's <Name>.exe is a launcher whose child would outlive Stop-Process.
$Exe = Get-Item (Join-Path $Archive "Windows\$Name\Binaries\Win64\$Name.exe") -ErrorAction SilentlyContinue
if (-not $Exe) { Write-Output "FAIL no $Name\Binaries\Win64\$Name.exe under $Archive\Windows"; exit 1 }

Remove-Item $Log -ErrorAction SilentlyContinue
$Arguments = @('-windowed', '-resx=960', '-resy=540', '-nosound', '-unattended', "-abslog=$Log", "-AniMantisGraph=$Graph", "-AniMantisCrowd=$Crowd", '-AniMantisWatch=2')
if ($Layer) { $Arguments += "-AniMantisLayer=$Layer" }
$Game = Start-Process $Exe.FullName -ArgumentList $Arguments -PassThru
$null = $Game | Wait-Process -Timeout $Seconds -ErrorAction SilentlyContinue
$Crashed = $Game.HasExited
if (-not $Game.HasExited) { Stop-Process -Id $Game.Id -Force }

$Failures = @()
if ($Crashed) { $Failures += "the game exited before $Seconds s" }
$Bad = Select-String -Path $Log -Pattern 'Assertion failed|Ensure condition failed|Fatal error' | Select-Object -First 3
foreach ($Line in $Bad) { $Failures += "log: $($Line.Line.Trim())" }
$Watch = @(Select-String -Path $Log -Pattern 'AniMantis watch: ' | ForEach-Object { $_.Line })
if ($Watch.Count -lt 3) { $Failures += "only $($Watch.Count) watch lines" }
$Expected = $Crowd + 1
foreach ($Line in $Watch) {
	if ($Line -notmatch "(\d+) active instances" -or [int]$Matches[1] -ne $Expected) { $Failures += "expected $Expected active instances: $Line"; break }
}
$Last = if ($Watch.Count) { $Watch[-1] } else { '' }
if ($ExpectLayer -and $Last -notmatch [regex]::Escape("$ExpectLayer x$Expected")) { $Failures += "last watch line lacks '$ExpectLayer x$Expected': $Last" }
if ($ExpectMatch -and -not ($Watch | Where-Object { $_ -match [regex]::Escape($ExpectMatch) })) { $Failures += "no watch line matched $ExpectMatch" }

if ($Failures.Count) {
	Write-Output "FAIL packaged check ($Name, log $Log)"
	$Failures | ForEach-Object { Write-Output "  $_" }
	exit 1
}
Write-Output "PASS packaged check ($Name): $($Watch.Count) watch lines; last: $($Last -replace '^.*AniMantis watch: ', '')"
