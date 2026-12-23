<#
.SYNOPSIS
    Cleanly unregisters OpenXR-SimGoggles from the Windows OpenXR 1.1 Implicit API Layer registry.
#>
param(
    [string]$InstallDir = "C:\Program Files\OpenXR-SimGoggles",
    [switch]$RemoveFiles
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
if (-not $isAdmin) {
    throw "Please run uninstall_layer.ps1 in an Administrator PowerShell window."
}

$regPath = "HKLM:\SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit"
$manifestDst = Join-Path $InstallDir "XR_APILAYER_SIMGOGGLES_core.json"

if (Test-Path $regPath) {
    Remove-ItemProperty -Path $regPath -Name $manifestDst -ErrorAction SilentlyContinue
    Write-Host "[OK] Removed registry entry: $manifestDst" -ForegroundColor Green
}

if ($RemoveFiles -and (Test-Path $InstallDir)) {
    Remove-Item $InstallDir -Recurse -Force
    Write-Host "[OK] Removed install directory: $InstallDir" -ForegroundColor Green
}
