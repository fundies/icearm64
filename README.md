# `icearm64` — Intel Ethernet E810 Driver for Windows 11 ARM64

Open-source **KMDF + NetAdapterCx 2.2** Universal Windows Driver bringing native **Intel Ethernet E810** (10/25/100GbE) networking to bare-metal **Windows 11 ARM64** systems (including AmpereOne / Ampere Altra / ARM64 workstations and servers).

> Looking for Broadcom NetXtreme-E BCM57414 25GbE ARM64 support? See the companion repository [`fundies/bnxtarm64`](https://github.com/fundies/bnxtarm64).

---

## Supported Hardware

| Hardware Family | PCI Hardware IDs | Link Speeds |
|---|---|---|
| Intel Ethernet E810-XXV (SFP28) | `PCI\VEN_8086&DEV_159B` | 1 / 10 / 25 GbE |
| Intel Ethernet E810-C (Backplane / QSFP / SFP) | `PCI\VEN_8086&DEV_1591`, `1592`, `1593`, `1599`, `159A` | 10 / 25 / 100 GbE |

## Features (`v0.8.1`)

- **Safe Mode Datapath:** Native ARM64 KMDF + NetAdapterCx 2.2 TX/RX ring datapath backed by Intel's BSD-3-Clause E810 shared hardware code
- **AdminQ & PHY Link Management:** Full firmware AdminQ bring-up, link state/speed negotiation (up to 25/100GbE), and live MAC/VSI hardware counter diagnostics
- **Explicit MAC Loopback Reset (`v0.8.1`):** Clears any lingering firmware MAC loopback (`ice_aq_set_mac_loopback(hw, false)`) during initialization so ports cleanly restore full 25GbE PHY link speed
- **MSI-X Interrupts:** Native ARM64 MSI-X dispatch for AdminQ and datapath queues
- **Universal Driver Compliance:** `DriverTargetPlatform=Universal`, `DIRID 13` (Run-from-DriverStore), `PnpLockdown=1`, passing `InfVerif /v /u`, `InfVerif /v /w`, and `ApiValidator -StrictCompliance:true`

---

## Installation (`.msi`, `.iso`, or `.zip`)

Download the latest release assets from the **Releases** tab:

- **`icearm64-<ver>-arm64.msi`** — Standalone ARM64 MSI installer (installs via `pnputil /add-driver ... /install` and cleanly removes on uninstall)
- **`icearm64-<ver>-arm64.iso`** — BMC VirtualMedia-compatible (`>= 4 MiB` padded ISO-9660 + Joliet) driver disk containing the driver package, `.msi`, public test cert (for test-signed CI builds), and `install.ps1`
- **`icearm64-<ver>-arm64.zip`** — Raw signed driver package (`icearm64.sys`, `icearm64.inf`, `icearm64.cat`)

### Prerequisites for Test-Signed CI Releases

If using a test-signed community release (not Microsoft WHQL/attestation signed):

1. Disable **Secure Boot** in UEFI firmware.
2. Enable Windows Test Mode from an elevated PowerShell prompt and reboot:
   ```powershell
   bcdedit /set testsigning on
   ```
3. Trust the release public test certificate (included in the `.iso` / `.zip` as `certs\test-signing.cer`):
   ```powershell
   Import-Certificate -FilePath .\certs\test-signing.cer -CertStoreLocation Cert:\LocalMachine\Root
   Import-Certificate -FilePath .\certs\test-signing.cer -CertStoreLocation Cert:\LocalMachine\TrustedPublisher
   ```
4. Run `icearm64-<ver>-arm64.msi` (or `.\install.ps1 -TrustTestCert` from the mounted `.iso`).

---

## Building Locally

### Option 1: NuGet WDK (same as GitHub Actions CI)

Requires Visual Studio 2022 with **Desktop development with C++** and **MSVC v143 ARM64 build tools**:

```powershell
nuget restore .\packages.config -PackagesDirectory .\packages
msbuild .\src\icearm64.vcxproj /p:Configuration=Release /p:Platform=ARM64 /t:Rebuild
```

### Option 2: Enterprise WDK (EWDK 26100)

From an EWDK build prompt (`LaunchBuildEnv.cmd`):

```cmd
msbuild src\icearm64.vcxproj /p:Configuration=Release /p:Platform=ARM64 /t:Rebuild
```

### Packaging `.msi` and `.iso`

```powershell
dotnet tool install --global wix --version 5.0.2
pwsh .\installer\wix\build-msi.ps1 -PkgDir .\src\build\ARM64\Release\icearm64 -OutDir .\out\release -Version 0.8.1.0
python .\installer\iso\build-iso.py --stage .\out\iso_stage --output .\out\release\icearm64-0.8.1.0-arm64.iso --volid ICEARM64 --min-mb 4
```

---

## License

- Original code, installer scripts, and Intel E810 shared code: **BSD-3-Clause** ([LICENSE](LICENSE))
- Third-party copyrights & upstream notices: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
