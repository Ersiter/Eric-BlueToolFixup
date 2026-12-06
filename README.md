<p align="center"><img src="Assets/bluetooth-icon.svg" width="160" alt="Eric-BlueToolFixup"></p>

<h1 align="center">Eric-BlueToolFixup</h1>
<p align="center"><b>Intel Bluetooth AirDrop, Instant Hotspot, A2DP and AirPods Spatial Audio for macOS</b><br>
Sonoma 14, Sequoia 15, Tahoe 26 and macOS 27 · x86_64 · a companion to Eric-AirportItlwm</p>

<p align="center">
<a href="https://github.com/Ersiter/Eric-BlueToolFixup/releases/latest"><img src="https://img.shields.io/github/v/release/Ersiter/Eric-BlueToolFixup?label=release" alt="Latest release"></a>
<img src="https://img.shields.io/badge/macOS-26%20Tahoe%20%7C%2015%20Sequoia%20%7C%2014%20Sonoma%20%7C%2027-blue" alt="Target macOS versions">
<img src="https://img.shields.io/badge/arch-x86__64-lightgrey" alt="x86_64">
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--2.0-green" alt="GPL-2.0 License"></a>
</p>

<p align="center"><a href="README.zh-CN.md">简体中文</a></p>

---

Bluetooth companion to [Eric-AirportItlwm](https://github.com/Ersiter/Eric-AirportItlwm). It extends Intel Bluetooth on macOS for AirDrop discovery, Instant Hotspot, AirPods A2DP audio, and Spatial Audio with head tracking, adapting automatically across macOS 14–27.

## Status

| Feature | System | Status |
|---|---|---|
| AirDrop BLE discovery | macOS 14–27 | ✅ Works |
| Instant Hotspot & BLE private-address pairing | macOS 14–27 | 🧪 Experimental |
| AirPods / Bluetooth audio (A2DP) | macOS 12–27 | ✅ Works |
| AirPods Spatial Audio & head tracking | macOS 14–27 | ✅ Works |

## Install

Install prerequisites in `Kernel → Add` in order, then download `BlueToolFixup.kext` from [Eric-BlueToolFixup Releases](https://github.com/Ersiter/Eric-BlueToolFixup/releases):

1. **USB port map** (`USBToolBox.kext` + `UTBMap.kext` or `USBMap.kext`) with Intel Bluetooth mapped as internal (`Type 255`).
2. **[`Lilu.kext`](https://github.com/acidanthera/Lilu/releases)** (first), followed by **[`IntelBluetoothFirmware.kext`](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/releases)** (required for Intel firmware loading).
3. **`BlueToolFixup.kext`** after `Lilu.kext`, replacing stock Acidanthera `BlueToolFixup.kext`.

> **Do not** enable `IntelBTPatcher.kext` (conflicts with `bluetoothd` patches) or `IntelBluetoothInjector.kext` (deprecated on macOS 12+). BlueToolFixup works standalone for AirPods/BT; AirDrop transfers also require [Eric-AirportItlwm](https://github.com/Ersiter/Eric-AirportItlwm/releases) (`-itlawdl`).

### Boot arguments

All default Intel Bluetooth patches run automatically without per-version tables: build-dependent sites are derived from `/usr/sbin/bluetoothd` at load, and constant-shape sites use static masked patterns (including the Tahoe/27 APFS compressed-page SIGBUS fix). Only `-btlfxstoredkey` (macOS 26.4 `25E246`) is opt-in. `-itlawdl` in AirportItlwm operates independently.

| Argument | Effect |
|---|---|
| `-btlfxoff` | Disable BlueToolFixup completely. |
| `-btlfxnointel` | Disable all default Intel patches; individual flags below can still re-enable specific paths. |
| `-btlfxnolocalkeys` | Disable reading paired LE device keys from the local System keychain. |
| `-btleadvlocalkeys` / `-btlfxlocalkeys` | Re-enable the local System keychain LE key read patch when using `-btlfxnointel`. |
| `-btlfxnoirklist` | Disable the hardware IRK resolving-list translation (`0xFCE9` → `0x2027/0x202d`). |
| `-btleadvirklist` / `-btlfxirklist` | Re-enable the hardware IRK resolving-list translation when using `-btlfxnointel`. |
| `-btlfxnospatial` | Disable the Spatial Audio and head-tracking bypass. |
| `-btlfxspatial` | Re-enable the Spatial Audio and head-tracking bypass when using `-btlfxnointel`. |
| `-btlfxa2dpcheck` | Re-enable the FastConnect A2DP Read Clock bypass when using `-btlfxnointel`. |
| `-btlfxadvsets` | Re-enable LE extended advertising and scanning patches when using `-btlfxnointel`. |
| `-btlfxnoadvaddr` | Disable the USB HCI per-set LE random-address hook. |
| `-btlfxadvaddr` | Re-enable per-set LE random advertising addresses when using `-btlfxnointel`. |
| `-btlfxnodup` | Re-enable scan duplicate filter bypass alongside `-btlfxnointel -btlfxadvsets`. |
| `-btlfxstoredkey` | Enable the Read Stored Link Key fallback descriptor patch on macOS 26.4 (`25E246`). |

## Reporting a problem

Start `Collect-EricWirelessDiagnostics.command` before reproducing and select Bluetooth device discovery. Include your Bluetooth controller, macOS build and observed behavior; send ZIPs containing system binaries privately. Report issues in [Issues](https://github.com/Ersiter/Eric-BlueToolFixup/issues).

I/O Registry properties `BlueToolAdvAddressHook`, `BlueToolAdvSetAddresses`, `BlueToolAdvReassertAddresses`, `BlueToolAdvAddressFailures`, `BlueToolLocalKeys`, `BlueToolIrkPatches`, `BlueToolIrkPipeHooks`, `BlueToolIrkAdds`, `BlueToolIrkResolutionSent`, `BlueToolIrkMarkersRewritten` and `BlueToolIrkEventMaskFixed` report USB HCI hook and IRK resolving-list state.

## Build

Requires Xcode on macOS. Run from the repository root:

```sh
version="$(git describe --tags --abbrev=0 2>/dev/null || echo 0.0.0)"
mkdir -p build

git clone https://github.com/acidanthera/MacKernelSDK.git build/MacKernelSDK
git -C build/MacKernelSDK checkout --detach 3f750085caa17ec3a7880f11c11bf4f48cd6a164

git clone https://github.com/acidanthera/BrcmPatchRAM.git build/BrcmPatchRAM
git -C build/BrcmPatchRAM checkout --detach 65389020769837e92e9fb939bac34bd9a3e25bb2
ln -s ../MacKernelSDK build/BrcmPatchRAM/MacKernelSDK

curl -L -o build/Lilu-1.7.2-DEBUG.zip https://github.com/acidanthera/Lilu/releases/download/1.7.2/Lilu-1.7.2-DEBUG.zip
unzip -q build/Lilu-1.7.2-DEBUG.zip -d build
cp -R build/Lilu.kext build/BrcmPatchRAM/

cp src/BlueToolFixup.cpp src/BtdAdvAddress.hpp src/BtdIrk.hpp src/BtdRuntime.hpp src/BtdSiteTable.hpp build/BrcmPatchRAM/BrcmPatchRAM/
cd build/BrcmPatchRAM
xcodebuild -project BrcmPatchRAM.xcodeproj -target BlueToolFixup -configuration Debug \
  ARCHS=x86_64 CODE_SIGNING_ALLOWED=NO MODULE_VERSION="$version" \
  SYMROOT="$PWD/products" OBJROOT="$PWD/obj" build
```

Output is at `build/BrcmPatchRAM/products/Debug/BlueToolFixup.kext` relative to the repository root. Release builds replace `-configuration Debug` with `-configuration Release GCC_GENERATE_DEBUGGING_SYMBOLS=NO` and run `strip -x` on the executable.

## Lineage

[Acidanthera/BrcmPatchRAM](https://github.com/acidanthera/BrcmPatchRAM) → BlueToolFixup by Dhinak G → this project, extending Intel Bluetooth on macOS for AirDrop, Instant Hotspot, A2DP and Spatial Audio.

## Credits

- [Acidanthera](https://github.com/acidanthera) and Dhinak G for BlueToolFixup, Lilu and MacKernelSDK.
- [crazyhulk](https://github.com/crazyhulk) and [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm) for BLE patch references.
- BTLEAdvFixup for establishing per-set random-address ordering (reimplemented locally as a single GPL-2.0 kext).
- [spatial-audio-intel](https://github.com/LeonardoNXT/spatial-audio-intel) for identifying the `ForceSpatialAudioMacOSSupport` gate in `bluetoothd`.
- [IntelBTUnified](https://github.com/laguillo/IntelBTUnified/releases/tag/v1.0.1) for the compressed-page SIGBUS diagnosis and workaround.
- [OpenIntelWireless](https://github.com/OpenIntelWireless/IntelBluetoothFirmware) and contributors for Intel Bluetooth firmware loading.

## License

The BlueToolFixup base retains [BrcmPatchRAM's GPL-2.0 license](LICENSE). Third-party patch references are credited at the relevant source sites.
