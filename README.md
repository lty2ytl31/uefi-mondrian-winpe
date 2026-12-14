# K60 WinPE

本项目为 Redmi K60（`mondrian`，高通 SM8475）适配 ARM64 WinPE。固件沿用设备的
ABL 与 BootShim，以只读方式访问内置 UFS，从 `userdata` 启动 Windows Boot Manager，
供后续调试 PE 驱动和准备 Windows 11 安装使用。

## 电脑端 UFS 读写验证

[UFS 平铺启动实验](docs/K60-UFS-BOOT.md) 在 ARM64 虚拟机中使用专用 Storport 驱动。
Windows 只枚举一个 16 GiB 的 NTFS 卷 `userdata`。两次冷启动后文件和选定的
用户设置均已读回。该配置单独构建，尚未在手机上启动。

## 实机结果

2026-12-10，K60 从 `boot_b` 上的 UEFI 固件正常重启，进入 **BYDJ PE V4.0.3** 桌面。
该版本基于 **Windows 11 26H1 ARM64（28000.1450）**。PE 启动卷位于 `userdata`，
使用 4096 字节逻辑扇区的 FAT32。固件从中加载 `\EFI\BOOT\BOOTAA64.EFI`，再由
Windows Boot Manager 把 WIM 装入内存。[BYDJ PE 官方发布](https://github.com/bydjpe-support/BYDJPE/releases/tag/20261112)

此前的只读探测已枚举 UFS LUN 0–5，六个 LUN 的主备 GPT 均通过 CRC 校验。
2026-12-12，实机已使用八核固件，任务管理器显示 8 核和 8 个逻辑处理器。
恢复原版 PE 后鼠标初始可用，拔插整个 Type-C 转接头后仍失效。
2026-12-13，已将包含[内存和 GPU ACPI 配置](docs/K60-WINPE.md#八核内存和-gpu-的-acpi-表)
和 [16 GB 动态内存映射](docs/K60-WINPE.md#16-gb-版动态内存映射)的八核固件
[写入 B 槽并重启](docs/K60-WINPE.md#16-gb-版写入记录)，保留原版 PE。
首版回退到 5518 MiB。安装[预留区兼容修订版](docs/K60-WINPE.md#k60-预留区兼容修订版)
后，UEFI 实机匹配了 6 段内存，诊断页报告 15078 MiB，代码 1。
原版 PE 已进入桌面，任务管理器显示 **16.0 GB**，其中硬件保留 1.3 GB，
系统可使用 14.7 GB。[实机内存读数](docs/K60-WINPE.md#修订版在原版-pe-中的内存读数)
八核构建方法见[桌面性能实验](docs/K60-WINPE.md#bydj-pe-桌面性能实验)。
实机镜像与 A/B 槽的交接记录见 [HANDOFF.md](HANDOFF.md)。

## 构建固件

以下命令使用 Debian 13 上的 EDK II `build` 和 LLVM 19，构建默认的单核 OTG 配置。
子模块检出使用仓库固定的版本。

```bash
sudo apt-get install git python3 build-essential clang-19 lld-19 llvm-19 \
  acpica-tools nasm binutils-aarch64-linux-gnu

git clone --recurse-submodules https://github.com/lty2ytl31/uefi-mondrian-winpe.git
cd uefi-mondrian-winpe

export WORKSPACE="$PWD"
export EDK_TOOLS_PATH="$WORKSPACE/Mu_Basecore/BaseTools"
export CONF_PATH="$WORKSPACE/Conf"
export PYTHON_COMMAND=python3
export CLANG_BIN=/usr/lib/llvm-19/bin/
export GCC5_AARCH64_PREFIX=aarch64-linux-gnu-
export PATH="$CLANG_BIN:$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$PATH"

export PACKAGES_PATH="$WORKSPACE/Platforms/Xiaomi:$WORKSPACE/Common/Mu:$WORKSPACE/Common/Mu_OEM_Sample"
PACKAGES_PATH="$PACKAGES_PATH:$WORKSPACE/Mu_Basecore:$WORKSPACE/Silicon/Qualcomm:$WORKSPACE/Silicon/Silicium"
PACKAGES_PATH="$PACKAGES_PATH:$WORKSPACE/Silicium-ACPI:$WORKSPACE/Silicium-ACPI/Platforms/Xiaomi:$WORKSPACE/Silicium-ACPI/Silicon/Qualcomm"

mkdir -p "$CONF_PATH"
for config in target tools_def build_rule; do
  if [ ! -f "$CONF_PATH/$config.txt" ]; then
    cp "$EDK_TOOLS_PATH/Conf/$config.template" "$CONF_PATH/$config.txt"
  fi
done

make -C "$EDK_TOOLS_PATH/Source/C" -j"$(nproc)"

for patch_name in K60-Ufs-Handoff K60-Native-Boot-Menu K60-Dwc3-Event-Ring K60-Dwc3-Reset-Recovery; do
  mu_patch="$WORKSPACE/Resources/MuPatches/$patch_name.patch"
  if ! git -C Mu_Basecore apply --reverse --check "$mu_patch" 2>/dev/null; then
    git -C Mu_Basecore apply "$mu_patch" || exit 1
  fi
done

build -a AARCH64 -p mondrianPkg/mondrian.dsc -b DEBUG -t CLANGPDB \
  -D FD_BASE=0xA7400000 -D FD_SIZE=0x300000 -D FD_BLOCKS=0x300 \
  -D DEVICE_MODEL=0 -D ENABLE_SECUREBOOT=0 \
  -D MONDRIAN_WINPE=1 -D MONDRIAN_UEFI_UFS=1 -D MONDRIAN_WINPE_USB=1
```

### 打包与临时启动

将生成的 3 MiB 固件与 BootShim 打包，再追加 `Resources/DTBs/mondrian.dtb`，
生成 Android boot image v4。

```bash
mkdir -p out
fd=Build/mondrianWinPeUsbPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd
cat BootShim/BootShim.bin "$fd" | gzip -n -9 > out/mondrian-winpe-usb.kernel
cat Resources/DTBs/mondrian.dtb >> out/mondrian-winpe-usb.kernel
python3 Resources/Scripts/mkbootimg.py --header_version 4 \
  --kernel out/mondrian-winpe-usb.kernel --output out/mondrian-winpe-usb.img
```

实机测试时，`userdata` 须已有兼容的 PE 启动卷。V4.0.3 使用官方发布包内
`data/BYDJ-PE.iso` 的引导文件，并将 `data/boot/BOOT/boot.wim` 放在卷内的
`sources/boot.wim`。手机进入 bootloader fastboot 后，先确认产品名为 `mondrian`，
再临时启动上面的固件镜像。

```bash
fastboot getvar product
fastboot boot out/mondrian-winpe-usb.img
```

其他构建配置、Stuart 命令和 UFS 探测方法见 [WinPE 构建与实测记录](docs/K60-WINPE.md)。

## USB OTG

固件沿用 ABL 的电源与时钟配置，初始化 eUSB2 PHY 后将 DWC3 切换到 USB 2.0 主机模式。
USB DMA 就绪后，固件发布 `PNP0D10`，供 PE 自带的 ARM64 xHCI 驱动绑定。
板级参数来自 [linux-mondrian 的 USB 设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L114)。

- [x] 通过 `Rescan USB storage` 找到 Ventoy 读卡器，从 `USB boot` 进入 ARM64 Ventoy 菜单。
- [x] 换接鼠标后进入内置 BYDJ PE V4.0.3 并移动鼠标指针。
- [ ] 验证 PE 中的键盘输入、鼠标点击和 U 盘文件读取。

如果外设无响应，记录设备指示灯和启动时的 `K60 USB clocks`、`K60 xHCI handoff`、
`K60 USB DMA`、`K60 USB ACPI` 四项。

## 上游与许可

固件基于 Project Silicium / Mu-Silicium 和原 K60 固件项目，平台包位于
`Platforms/Xiaomi/mondrianPkg`。平台代码采用 BSD-2-Clause-Patent，上游组件保留各自许可。
[原 K60 固件项目](https://github.com/Emilelu/uefi-mondrian) · [仓库许可](LICENSE)
