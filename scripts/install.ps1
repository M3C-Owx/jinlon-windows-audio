# Jinlon Windows Audio Driver Installer (v1.0.0)
# Run from an elevated PowerShell. Silent (plays no test sounds).
$ErrorActionPreference = 'Continue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Please run this script as Administrator.'
}

Write-Host '== 1. Creating System Restore point'
try {
    Enable-ComputerRestore -Drive "$env:SystemDrive\" -ErrorAction SilentlyContinue
    Checkpoint-Computer -Description 'Before Jinlon Windows Audio Driver' -RestorePointType MODIFY_SETTINGS -ErrorAction Stop
    Write-Host '   Created.'
} catch {
    Write-Warning "   Skipped restore point: $($_.Exception.Message)"
}

Write-Host '== 2. Importing test certificate (LocalMachine Root + TrustedPublisher)'
$cer = Join-Path $here 'jinlon-test.cer'
if (-not (Test-Path $cer)) { throw "Certificate not found: $cer" }
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
Import-Certificate -FilePath $cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null

Write-Host '== 3. Enabling Windows test-signing mode'
& bcdedit.exe /set '{current}' testsigning on
if ($LASTEXITCODE -ne 0) { throw 'bcdedit failed (disable Secure Boot in UEFI if enabled).' }

Write-Host '== 4. Installing driver packages (sklhdaudbus, max98357a, rt5682, jinlonaudio)'
$rebootNeeded = $false
foreach ($p in 'sklhdaudbus\sklhdaudbus.inf', 'max98357a\max98357a.inf', 'rt5682\rt5682.inf', 'jinlonaudio\jinlonaudio.inf') {
    $full = Join-Path $here $p
    if (-not (Test-Path $full)) { Write-Warning "   Missing: $p"; continue }
    Write-Host "   Installing $p ..."
    & pnputil.exe /add-driver $full /install
    Write-Host "   -> exit $LASTEXITCODE"
    if ($LASTEXITCODE -eq 3010) { $rebootNeeded = $true }
}

Write-Host ''
if ($rebootNeeded) {
    Write-Host 'Done. Please REBOOT your Chromebook to complete installation.'
} else {
    Write-Host 'Done. If this is a first-time install, REBOOT so test-signing takes effect.'
}
