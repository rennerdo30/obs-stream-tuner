# Builds artifacts/obs-gpu-select-setup.exe from an existing build.
#   scripts/package.ps1 -MakeNsis <makensis.exe>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$MakeNsis)
$ErrorActionPreference = 'Stop'

$root = Split-Path $PSScriptRoot
$version = (Get-Content (Join-Path $root 'buildspec.json') -Raw | ConvertFrom-Json).version
$artifacts = Join-Path $root 'artifacts'
$stage = Join-Path $artifacts 'stage'
$output = Join-Path $artifacts 'obs-gpu-select-setup.exe'

New-Item -ItemType Directory -Force -Path $stage | Out-Null
cmake --install (Join-Path $root 'build_x64') --config RelWithDebInfo --prefix $stage
if ($LASTEXITCODE) { throw 'cmake --install failed' }
$plugin = Join-Path $stage 'obs-gpu-select'
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $plugin 'LICENSE.txt') -Force

& $MakeNsis /V2 /WX /INPUTCHARSET UTF8 "/DVERSION=$version" "/DSRC=$plugin" "/DOUTFILE=$output" (Join-Path $root 'installer/obs-gpu-select.nsi')
if ($LASTEXITCODE) { throw 'makensis failed' }
Write-Host "Built $output ($version)"
