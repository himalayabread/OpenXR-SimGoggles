<#
.SYNOPSIS
    Installs and registers OpenXR-SimGoggles as a Windows OpenXR 1.1 Implicit API Layer.
    Requires Administrator privileges for HKLM OpenXR registry write.
#>
param(
    [string]$SourceDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "build"),
    [string]$InstallDir = "C:\Program Files\OpenXR-SimGoggles",
    [switch]$AllowUnsignedForLocalTest
)

$ErrorActionPreference = "Stop"

$dllSrc  = Join-Path $SourceDir "OpenXR-SimGoggles.dll"
$jsonSrc = Join-Path $SourceDir "XR_APILAYER_SIMGOGGLES_core.json"
$cliSrc  = Join-Path $SourceDir "SimGoggles-CLI.exe"

if (-not (Test-Path $dllSrc) -or -not (Test-Path $jsonSrc)) {
    throw "Build artifacts missing in $SourceDir. Run build.bat first."
}

$sig = Get-AuthenticodeSignature $dllSrc
if ($sig.Status -ne "Valid" -and -not $AllowUnsignedForLocalTest) {
    throw "Refusing to register unsigned OpenXR-SimGoggles.dll (status: $($sig.Status)). Sign it via scripts\sign_certum.ps1 first, or pass -AllowUnsignedForLocalTest for non-EAC local testing."
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    throw "Please run install_layer.ps1 in an Administrator PowerShell window."
}

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
Copy-Item $dllSrc  (Join-Path $InstallDir "OpenXR-SimGoggles.dll") -Force
Copy-Item $jsonSrc (Join-Path $InstallDir "XR_APILAYER_SIMGOGGLES_core.json") -Force
if (Test-Path $cliSrc) {
    Copy-Item $cliSrc (Join-Path $InstallDir "SimGoggles-CLI.exe") -Force
}

$regPath = "HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit"
if (-not (Test-Path $regPath)) {
    New-Item -Path $regPath -Force | Out-Null
}

$manifestDst = Join-Path $InstallDir "XR_APILAYER_SIMGOGGLES_core.json"
# Value 0 = enabled in Khronos OpenXR implicit layer registry convention
New-ItemProperty -Path $regPath -Name $manifestDst -Value 0 -PropertyType DWord -Force | Out-Null

# Ensure user config exists without overwriting existing custom tweaks
$cfgDir = Join-Path $env:LOCALAPPDATA "OpenXR-SimGoggles"
$cfgFile = Join-Path $cfgDir "simgoggles.ini"
if (-not (Test-Path $cfgFile)) {
    New-Item -ItemType Directory -Force -Path $cfgDir | Out-Null
    Copy-Item (Join-Path (Split-Path -Parent $PSScriptRoot) "config\simgoggles.ini.example") $cfgFile -Force
}

Write-Host "[OK] Installed to: $InstallDir" -ForegroundColor Green
Write-Host "[OK] Registered  : $manifestDst = 0 (Enabled)" -ForegroundColor Green
Write-Host "[OK] Config file : $cfgFile" -ForegroundColor Green
