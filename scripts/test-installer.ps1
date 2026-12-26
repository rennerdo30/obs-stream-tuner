# Installs a real OBS and the plugin, checks that OBS loads it, and uninstalls.
# CI ONLY: it changes the machine it runs on.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$ObsVersion,
    [Parameter(Mandatory)][string]$ObsHash
)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true') { throw 'test-installer.ps1 runs only on disposable CI runners.' }

$obsUrl = "https://github.com/obsproject/obs-studio/releases/download/$obsVersion/OBS-Studio-$obsVersion-Windows-x64-Installer.exe"
$obs = Join-Path $env:ProgramFiles 'obs-studio\bin\64bit\obs64.exe'
$plugin = Join-Path $env:ProgramData 'obs-studio\plugins\obs-gpu-select'
$dll = Join-Path $plugin 'bin\64bit\obs-gpu-select.dll'
$helper = Join-Path $plugin 'bin\64bit\obs-gpu-select-helper.exe'
$uninstaller = Join-Path $plugin 'uninstall.exe'
$key = 'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\obs-gpu-select'
$config = Join-Path $env:APPDATA 'obs-studio'
$userIni = Join-Path $config 'user.ini'
$version = (Get-Content (Join-Path (Split-Path $PSScriptRoot) 'buildspec.json') -Raw | ConvertFrom-Json).version

function Run([string]$File, [string[]]$Arguments, [int]$Seconds = 180) {
    $p = Start-Process -FilePath $File -ArgumentList $Arguments -PassThru
    if (!$p.WaitForExit($Seconds * 1000)) { $p.Kill(); throw "$File $Arguments timed out" }
    return $p.ExitCode
}

function Assert([bool]$Condition, [string]$Message) { if (!$Condition) { throw $Message } }

function Wait-Until([scriptblock]$Condition, [int]$Seconds, [string]$Message) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while (!(& $Condition)) {
        if ((Get-Date) -gt $deadline) { throw $Message }
        Start-Sleep -Milliseconds 250
    }
}

Write-Host "1. Install OBS $obsVersion"
$obsSetup = Join-Path $env:RUNNER_TEMP 'obs-setup.exe'
Invoke-WebRequest $obsUrl -OutFile $obsSetup
Assert ((Get-FileHash $obsSetup -Algorithm SHA256).Hash -eq $obsHash) 'OBS checksum mismatch'
Assert ((Run $obsSetup '/S' 300) -eq 0) 'OBS setup failed'
Wait-Until { Test-Path $obs } 60 'obs64.exe missing'

Write-Host '2. Install the plugin, then again over itself like an update'
foreach ($i in 1, 2) {
    Assert ((Run $Setup '/S') -eq 0) 'Setup failed'
    Assert ((Test-Path $dll) -and (Test-Path $helper)) 'Plugin files missing'
    Assert ((Get-ItemProperty $key).DisplayVersion -eq $version) 'Wrong version in Installed apps'
}
$writable = (Get-Acl $plugin).Access | Where-Object { $_.IdentityReference -like '*\Users' -and $_.FileSystemRights -match 'Write|Create|Modify|FullControl' }
Assert (!$writable) 'Normal users can write to the plugin folder'

Write-Host '3. OBS loads the plugin'
New-Item -ItemType Directory -Force $config | Out-Null
"[General]`nFirstRun=true`nEnableAutoUpdates=false`n" | Set-Content $userIni -NoNewline
$p = Start-Process -FilePath $obs -WorkingDirectory (Split-Path $obs) -ArgumentList '--disable-updater', '--minimize-to-tray', '--multi' -PassThru
$log = { Get-ChildItem (Join-Path $config 'logs') -Filter *.txt -ErrorAction SilentlyContinue | Get-Content -Raw }
try {
    Wait-Until { (& $log) -match '\[obs-gpu-select\] OBS renders on' } 90 'OBS did not finish loading the plugin'

    Write-Host '4. Setup refuses to replace the plugin while OBS is open'
    Assert ((Run $Setup '/S') -eq 2) 'Setup ran although OBS was open'

    Write-Host '5. The helper installs an update once OBS closes and opens OBS again'
    $copy = Join-Path $env:RUNNER_TEMP 'helper-copy.exe'
    $update = Join-Path $env:RUNNER_TEMP 'update-setup.exe'
    Copy-Item $helper $copy
    Copy-Item $Setup $update
    Remove-ItemProperty $key DisplayVersion # comes back only if the setup really ran
    $hash = (Get-FileHash $update -Algorithm SHA256).Hash.ToLower()
    $h = Start-Process $copy -ArgumentList "update $($p.Id) `"$update`" $hash -- `"$obs`" --disable-updater --minimize-to-tray --multi" -PassThru
    $p.Kill()
    Assert ($h.WaitForExit(120000)) 'Helper timed out'
    Assert ($h.ExitCode -eq 0) "Helper failed with $($h.ExitCode)"
    Assert ((Get-ItemProperty $key).DisplayVersion -eq $version) 'The update was not installed'
    Assert (!(Test-Path $update)) 'The downloaded setup was left behind'
    Wait-Until { Get-Process obs64 -ErrorAction SilentlyContinue } 30 'OBS was not opened again'
} finally {
    & $log | Out-String -Stream | Select-String 'obs-gpu-select|Loading up D3D11|Adapter \d' | Write-Host
    Get-Process obs64 -ErrorAction SilentlyContinue | ForEach-Object { $_.Kill(); $_.WaitForExit() }
}

Write-Host '6. Uninstall gives OBS its default graphics card back'
"[General]`r`nFirstRun=true`r`n[Video]`r`nAdapterIdx=3`r`n[ObsGpuSelect]`r`nGpu=x`r`n" | Set-Content $userIni -NoNewline
Assert ((Run $uninstaller '/S') -eq 0) 'Uninstall failed'
# The NSIS uninstaller continues from a copy in TEMP.
Wait-Until { !(Test-Path $plugin) } 60 'Plugin folder still present'
Assert (!(Test-Path $key)) 'Installed apps entry still present'
$ini = Get-Content $userIni -Raw
Assert ($ini -eq "[General]`r`nFirstRun=true`r`n[Video]`r`nAdapterIdx=0`r`n") "Settings not reset: $ini"
Assert (Test-Path $obs) 'OBS itself is gone'
Write-Host 'Installer lifecycle passed.'
