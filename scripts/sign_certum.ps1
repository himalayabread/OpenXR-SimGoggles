<#
.SYNOPSIS
    Signs OpenXR-SimGoggles.dll and SimGoggles-CLI.exe with a Certum Open Source Code Signing
    certificate (SimplySign Cloud HSM or smart card) and applies an RFC 3161 timestamp so
    signed binaries remain valid after the certificate expires.

.EXAMPLE
    # 1. Log in to the Certum SimplySign Desktop app on Windows first.
    # 2. Run this script (auto-selects your Certum Open Source Code Signing cert from Windows cert store):
    .\scripts\sign_certum.ps1

    # Or specify an explicit certificate SHA-1 thumbprint:
    .\scripts\sign_certum.ps1 -Thumbprint "YOUR_CERT_SHA1_THUMBPRINT"
#>
param(
    [string]$BuildDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "build"),
    [string]$Thumbprint = "",
    [string]$SubjectFilter = "Open Source Developer",
    [string]$TimestampUrl = "http://time.certum.pl/"
)

$ErrorActionPreference = "Stop"

# Locate Windows SDK x64 signtool.exe
$signtool = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin" -Recurse -Filter "signtool.exe" -ErrorAction SilentlyContinue |
    Where-Object { $_.FullName -like "*\x64\signtool.exe" } |
    Sort-Object FullName -Descending |
    Select-Object -First 1

if (-not $signtool) {
    throw "signtool.exe (Windows 10/11 SDK x64) not found."
}

$targets = @(
    (Join-Path $BuildDir "OpenXR-SimGoggles.dll"),
    (Join-Path $BuildDir "SimGoggles-CLI.exe")
)

foreach ($t in $targets) {
    if (-not (Test-Path $t)) {
        throw "Target binary not found: $t (run build.bat first)"
    }
}

Write-Host "Using signtool  : $($signtool.FullName)" -ForegroundColor Cyan
Write-Host "Timestamp server: $TimestampUrl" -ForegroundColor Cyan

foreach ($t in $targets) {
    Write-Host "`nSigning $t ..." -ForegroundColor Yellow
    $argsList = @("sign", "/fd", "SHA256", "/tr", $TimestampUrl, "/td", "SHA256")
    if ($Thumbprint) {
        $argsList += @("/sha1", $Thumbprint)
    } else {
        $argsList += @("/n", $SubjectFilter)
    }
    $argsList += $t

    & $signtool.FullName @argsList
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed for $t (exit $LASTEXITCODE). Make sure SimplySign Desktop is signed in."
    }

    Write-Host "Verifying Authenticode + Timestamp on $t ..." -ForegroundColor Green
    & $signtool.FullName verify /pa /v $t
    if ($LASTEXITCODE -ne 0) {
        throw "Signature verification failed for $t"
    }

    $psSig = Get-AuthenticodeSignature $t
    Write-Host "PowerShell Status: $($psSig.Status) | Signer: $($psSig.SignerCertificate.Subject)" -ForegroundColor Green
}

Write-Host "`n[DONE] All binaries signed and timestamped successfully." -ForegroundColor Green
