<#
Installs the AniMantis dialect profile for the NodeLang VS Code extension on Windows (twin of install.sh): runs
install.ps1 of the NodeLang plugin first (next to this plugin, or $env:NODELANG_DIR), then copies this data-only extension into
%USERPROFILE%\.vscode\extensions\razielsun.animantis-vscode-<version>.
  -ExtensionsDir <dir>   install somewhere else
  -SkipCli               do not build the nodelang CLI
Exit: 0 ok, 2 failed step. Restart VS Code (or "Developer: Reload Window") afterwards.
#>
param([string] $ExtensionsDir = '', [switch] $SkipCli)
$ErrorActionPreference = 'Stop'
$Here = $PSScriptRoot
function Fail([string] $Message) { Write-Host "install: $Message" -ForegroundColor Red; exit 2 }
$NodeLang = if ($env:NODELANG_DIR) { $env:NODELANG_DIR } else { Join-Path $Here '..\..\..\UnrealNodeLang' }
# Or next to the repository that holds AniMantis and AniMantisNodeLang.
if (-not $env:NODELANG_DIR -and -not (Test-Path $NodeLang)) { $NodeLang = Join-Path $Here '..\..\..\..\UnrealNodeLang' }
if (-not (Test-Path (Join-Path $NodeLang 'Source\ThirdParty\NodeLangLibrary\editors\vscode\install.ps1'))) { Fail "no UnrealNodeLang plugin at $NodeLang (set NODELANG_DIR)" }
$Forward = @{}
if ($ExtensionsDir) { $Forward.ExtensionsDir = $ExtensionsDir }
if ($SkipCli) { $Forward.SkipCli = $true }
& (Join-Path $NodeLang 'Source\ThirdParty\NodeLangLibrary\editors\vscode\install.ps1') @Forward
if ($LASTEXITCODE -ne 0) { Fail 'NodeLang extension install failed' }
$Version = (Get-Content -Raw (Join-Path $Here 'package.json') | ConvertFrom-Json).version
if (-not $ExtensionsDir) { $ExtensionsDir = Join-Path $env:USERPROFILE '.vscode\extensions' }
Get-ChildItem -LiteralPath $ExtensionsDir -Directory -Filter 'razielsun.animantis-vscode-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
Get-ChildItem -LiteralPath $ExtensionsDir -Directory -Filter 'local.animantis-vscode-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force  # before the extension had a publisher
$Target = Join-Path $ExtensionsDir "razielsun.animantis-vscode-$Version"
New-Item -ItemType Directory -Force $Target | Out-Null
foreach ($Item in 'package.json', 'animantis.profile.json', 'animantis.schema.json') { Copy-Item -Force (Join-Path $Here $Item) $Target }
Write-Host "installed: $Target"
exit 0
