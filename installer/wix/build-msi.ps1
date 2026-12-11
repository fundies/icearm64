# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 Greg Williamson
#
# Builds the standalone ARM64 MSI installer for icearm64 using WiX v5 CLI + WixToolset.Util.wixext.

param(
    [Parameter(Mandatory = $true)]
    [string]$PkgDir,

    [Parameter(Mandatory = $true)]
    [string]$OutDir,

    [string]$Version = '0.8.1.0'
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$helperScript = Join-Path $PSScriptRoot 'install-driver.ps1'
$licensePath = Join-Path $repoRoot 'LICENSE'
$noticesPath = Join-Path $repoRoot 'THIRD_PARTY_NOTICES.md'

New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

# Ensure WiX Util extension (for WixQuietExec64) is installed
& wix extension add -g WixToolset.Util.wixext/5.0.2 2>$null | Out-Null

$outMsi = Join-Path $OutDir "icearm64-$Version-arm64.msi"
Write-Host "Building $outMsi..."
& wix build (Join-Path $PSScriptRoot 'DriverInstaller.wxs') `
    -arch arm64 `
    -ext WixToolset.Util.wixext `
    -d "ProductName=Intel Ethernet E810 ARM64 Driver (icearm64)" `
    -d "ProductVersion=$Version" `
    -d "UpgradeCode={8086159B-4B2C-4E10-9F53-8086159B0001}" `
    -d "DriverName=icearm64" `
    -d "SourceDir=$PkgDir" `
    -d "HelperScript=$helperScript" `
    -d "LicensePath=$licensePath" `
    -d "NoticesPath=$noticesPath" `
    -o $outMsi
if ($LASTEXITCODE -ne 0) { throw "WiX build failed for icearm64" }

Write-Host "Built ARM64 MSI cleanly: $outMsi"
