<p align="center"><img src="Assets/bluetooth-icon.svg" width="160" alt="Eric-BlueToolFixup"></p>

<h1 align="center">Eric-BlueToolFixup</h1>
<p align="center"><b>为 macOS 上的 Intel 蓝牙补全隔空投送、即时热点、A2DP 与空间音频能力</b><br>
macOS 14–27 · x86_64 · Eric-AirportItlwm 配套项目</p>

<p align="center"><a href="README.md">English</a></p>

---

[Eric-AirportItlwm](https://github.com/Ersiter/Eric-AirportItlwm) 的蓝牙配套驱动，为 macOS 上的 Intel 蓝牙补全隔空投送蓝牙发现、即时热点、AirPods 音频与空间音频（含头部追踪），自动适配 macOS 14–27。

## 功能状态

| 功能 | 系统 | 状态 |
|---|---|---|
| 隔空投送蓝牙发现 | macOS 14–27 | ✅ 可用 |
| 即时热点与 BLE 私有地址配对 | macOS 14–27 | ✅ 可用 |
| AirPods / 蓝牙音频（A2DP） | macOS 12–27 | ✅ 可用 |
| AirPods 空间音频与头部追踪 | macOS 14–27 | ✅ 可用 |

## 安装

按顺序在 `Kernel → Add` 中配置前置驱动，再从 [Eric-BlueToolFixup Releases](https://github.com/Ersiter/Eric-BlueToolFixup/releases) 下载 `BlueToolFixup.kext`：

1. **USB 端口定制**（`USBToolBox.kext` + `UTBMap.kext` 或 `USBMap.kext`），确保 Intel 蓝牙端口设为内建（`Type 255`）。
2. **[`Lilu.kext`](https://github.com/acidanthera/Lilu/releases)**（须排最前），其后加载 **[`IntelBluetoothFirmware.kext`](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/releases)**（必需，用于注入 Intel 蓝牙固件）。
3. **`BlueToolFixup.kext`** 放在 `Lilu.kext` 之后，替换原版 Acidanthera `BlueToolFixup.kext`。

> **切勿**同时启用 `IntelBTPatcher.kext`（与本驱动的 `bluetoothd` 补丁冲突）或 `IntelBluetoothInjector.kext`（macOS 12+ 已废弃）。本驱动可独立用于 AirPods/蓝牙；隔空投送传文件另需搭配 [Eric-AirportItlwm](https://github.com/Ersiter/Eric-AirportItlwm/releases)（`-itlawdl`）。

### 启动参数

所有默认 Intel 蓝牙补丁均自动生效，无需维护分版本表：随构建变化的站点在加载时从 `/usr/sbin/bluetoothd` 自动推导，形态恒定的站点使用静态掩码匹配（同时包含 macOS 26–27 下的 APFS 压缩页 SIGBUS 修复）。仅 `-btlfxstoredkey` 默认关闭需手动启用。`-itlawdl` 为 Wi-Fi 独立参数。

| 参数 | 作用 |
|---|---|
| `-btlfxoff` | 完全关闭 BlueToolFixup。 |
| `-btlfxnointel` | 关闭所有默认 Intel 补丁，仍可通过下方单项开关单独启用。 |

<details>
<summary>单项控制与排查参数</summary>

| 参数 | 作用 |
|---|---|
| `-btlfxnolocalkeys` | 关闭从本地 System 钥匙串读取已配对 LE 设备密钥的补丁。 |
| `-btleadvlocalkeys` / `-btlfxlocalkeys` | 搭配 `-btlfxnointel` 时，单独启用本地钥匙串读取补丁。 |
| `-btlfxnoirklist` | 关闭硬件 IRK 解析列表转换（`0xFCE9` → `0x2027/0x202d`）。 |
| `-btleadvirklist` / `-btlfxirklist` | 搭配 `-btlfxnointel` 时，单独启用硬件 IRK 解析列表转换。 |
| `-btlfxnospatial` | 关闭空间音频与头部追踪绕过补丁。 |
| `-btlfxspatial` | 搭配 `-btlfxnointel` 时，单独重新启用空间音频与头部追踪绕过补丁。 |
| `-btlfxa2dpcheck` | 搭配 `-btlfxnointel` 时，单独重新启用 FastConnect A2DP Read Clock 绕过补丁。 |
| `-btlfxadvsets` | 搭配 `-btlfxnointel` 时，单独重新启用 LE 扩展广播与扫描补丁。 |
| `-btlfxnoadvaddr` | 关闭 USB HCI 逐广播集 LE 随机地址钩子。 |
| `-btlfxadvaddr` | 搭配 `-btlfxnointel` 时，单独启用逐广播集 LE 随机地址处理。 |
| `-btlfxnodup` | 搭配 `-btlfxnointel -btlfxadvsets` 时，关闭扫描去重过滤。 |
| `-btlfxstoredkey` | 在 macOS 26.4（`25E246`）上启用 Read Stored Link Key 回退描述符补丁。 |

</details>

## 反馈问题

复现前运行 `Collect-EricWirelessDiagnostics.command` 并选择蓝牙设备发现，注明蓝牙型号、macOS 版本与现象，含系统二进制的 ZIP 请私信发送。问题反馈至 [Issues](https://github.com/Ersiter/Eric-BlueToolFixup/issues)。

I/O Registry 属性 `BlueToolAdvAddressHook`、`BlueToolAdvSetAddresses`、`BlueToolAdvReassertAddresses`、`BlueToolAdvAddressFailures`、`BlueToolLocalKeys`、`BlueToolIrkPatches`、`BlueToolIrkPipeHooks`、`BlueToolIrkAdds`、`BlueToolIrkResolutionSent`、`BlueToolIrkMarkersRewritten` 和 `BlueToolIrkEventMaskFixed` 用于排查 USB HCI 钩子与 IRK 解析列表状态。

## 编译

需 macOS 上的 Xcode。在仓库根目录执行：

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

产物位于 `build/BrcmPatchRAM/products/Debug/BlueToolFixup.kext`（路径从仓库根目录计）。Release 版将 `-configuration Debug` 换成 `-configuration Release GCC_GENERATE_DEBUGGING_SYMBOLS=NO` 构建，再对可执行文件执行 `strip -x`。

## 源流

[Acidanthera/BrcmPatchRAM](https://github.com/acidanthera/BrcmPatchRAM) → Dhinak G 的 BlueToolFixup → 本项目，扩展 Intel 蓝牙在 macOS 下的隔空投送、即时热点、A2DP 与空间音频支持。

## 致谢

- [Acidanthera](https://github.com/acidanthera) 与 Dhinak G：BlueToolFixup、Lilu 和 MacKernelSDK。
- [crazyhulk](https://github.com/crazyhulk) 与 [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)：BLE 补丁参考。
- BTLEAdvFixup：确立逐广播集随机地址时序（本仓已独立实现以保持单一 GPL-2.0 kext）。
- [spatial-audio-intel](https://github.com/LeonardoNXT/spatial-audio-intel)：定位 `bluetoothd` 中的 `ForceSpatialAudioMacOSSupport` 门控。
- [IntelBTUnified](https://github.com/laguillo/IntelBTUnified/releases/tag/v1.0.1)：压缩页 SIGBUS 诊断与处理思路。
- [OpenIntelWireless](https://github.com/OpenIntelWireless/IntelBluetoothFirmware) 与贡献者：Intel 蓝牙固件加载。

## 许可

BlueToolFixup 基础代码沿用 [BrcmPatchRAM 的 GPL-2.0 许可证](LICENSE)。第三方补丁参考在相应源码位置署名。
