# Redmi K60 ARM64 WinPE

WinPE 模式使用 K60 的 ABL、BootShim、帧缓冲和实体按键。固件从 ABL
交给它的只读 GPT 内存盘中的 FAT32 EFI 系统分区启动 ARM64 Windows
Boot Manager。FADT 和 GTDT 来自同为 SM8475 的 Palima 包。

早期 ADK WinPE 使用八核表，在实机上启动到 Windows 内核后触发
MULTIPROCESSOR_CONFIGURATION_NOT_SUPPORTED（0x3E）。默认配置的
DSDT 和 MADT 仅枚举启动核心 CPU0，并保留 GICv3 和 ITS。完整 BYDJ PE
使用的八核测试配置见[桌面性能实验](#bydj-pe-桌面性能实验)。
[Microsoft 停止代码文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0x3e--multiprocessor-configuration-not-supported)

2026-12-10，Redmi K60 实机通过 fastboot 临时启动单核镜像，用户确认
进入了 ARM64 WinPE 命令提示符。对应产物为 out/mondrian-winpe.img，
校验值保存在 out/mondrian-winpe.sha256。

板级核对使用 [linux-mondrian 的设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian.dts)
及其 SM8450 SoC 描述。CPU MPIDR、GICD、GICR、ITS、定时器中断和 PSCI
调用方式均与所选 ACPI 表核对过。后续接入 UFS 时要使用 K60 的
SM8475 PHY（0x01d80000）、GPIO 210 和板级电源配置。

## 构建

在已准备 Mu 构建依赖的仓库根目录运行。

~~~sh
stuart_build -c Platforms/Xiaomi/mondrianPkg/DeviceBuild.py \
  TARGET=DEBUG FD_BASE=0xA7400000 FD_SIZE=0x300000 FD_BLOCKS=0x300 \
  DEVICE_MODEL=0 ENABLE_SECUREBOOT=0 MONDRIAN_WINPE=1
~~~

用 Microsoft ADK 的 ARM64 WinPE 媒体目录打包，需要 Python 3.11 以上、
mtools 和 sgdisk。脚本使用该目录的 EFI、Boot 和 sources/boot.wim。首次验证使用
ADK 2004 的 ARM64 WinPE，以适应 K60 的 ABL 暂存空间。
[Microsoft ADK 下载](https://learn.microsoft.com/en-us/windows-hardware/get-started/adk-install)

~~~sh
python3 scripts/build-winpe-bootimg.py --media out/winpe-media
~~~

## 实机验收

将已解锁的 K60 进入 bootloader fastboot。以下命令临时加载镜像。

~~~sh
fastboot getvar product
fastboot boot out/mondrian-winpe.img
~~~

- `K60 WinPE: RAM disk unavailable` 表示需要检查 ABL 传入的 initrd 地址和大小。
- `K60 WinPE: no EFI boot volume on the RAM disk` 表示固件找到了内存盘，
  EFI 系统分区尚未挂载。
- `K60 WinPE: loading \EFI\BOOT\BOOTAA64.EFI` 表示 UEFI 已找到 FAT 和 ACPI，
  正在尝试启动 Windows Boot Manager。
- WinPE 命令提示符出现后，运行 `ver` 即可确认已经进入 Windows。

UEFI 启动失败后将停在错误画面。记录最后几行，长按电源键和音量减键可返回
bootloader fastboot。

## UFS 只读测试

UFS 测试版用独立的 ACPI SSDT 把控制器交给 WinPE 自带的 StorUFS。
硬件 ID、控制器窗口和中断沿用同 SoC 的 Nothing Phone (2) 描述，并与
K60 设备树中的 UFS 控制器地址和 SPI 265 核对。
[Pong 的 UFS ACPI](https://github.com/Project-Silicium/Silicium-ACPI/blob/d95abf48088db3ee186d9c218d924fdfecd0673d/Platforms/Nothing/pong/Decompiled/DSDT.dsl#L59-L98)
[K60 的 UFS 设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-ufs.dtsi)

打包工具在临时 WIM 副本里预设 SAN OfflineAll 和禁用自动挂载。
测试程序启动后确认 WinPE 策略和每个 UFS 磁盘的离线、只读属性。
读取测试查询分区表，并尝试读 LBA 1。结果直接显示在 WinPE 命令提示符。
[Microsoft SAN 策略](https://learn.microsoft.com/en-us/windows/win32/api/vds/ne-vds-vds_san_policy)

在基本工具之外，需要 ARM64 LLVM-MinGW、wimlib 和 Python hivex。

~~~sh
stuart_build -c Platforms/Xiaomi/mondrianPkg/DeviceBuild.py \
  TARGET=DEBUG FD_BASE=0xA7400000 FD_SIZE=0x300000 FD_BLOCKS=0x300 \
  DEVICE_MODEL=0 ENABLE_SECUREBOOT=0 MONDRIAN_WINPE=1 MONDRIAN_WINPE_UFS=1

mkdir -p out
aarch64-w64-mingw32-clang -std=c11 -O2 -static \
  -o out/k60-ufs-read.exe scripts/winpe-ufs-probe.c \
  -lsetupapi -lcfgmgr32 -ladvapi32 -luser32

python3 scripts/build-winpe-bootimg.py --media out/winpe-media \
  --ufs-probe out/k60-ufs-read.exe
fastboot boot out/mondrian-winpe-ufs.img
~~~

### 实机排查记录

- 使用同一份只读测试 WIM，关闭 UFS SSDT 后进入 WinPE。策略检查通过，探测程序报告 0 块 UFS 磁盘。
- 加载 UFS SSDT 和 StorUFS 后重启。测试镜像在 WinPE 默认启动项设置
  `nocrashautoreboot` 后仍重启。[Microsoft BCD 启动选项](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/bcdedit--set)
- 保留 UFS SSDT，禁用 StorUFS 服务并从测试 WIM 移除驱动副本后，实机再次进入 WinPE。
  这把故障缩小到 StorUFS 的控制器接管流程。
- UFS 固件在启动 Windows 前读取 GCC、UFSHCI 和 APPS SMMU 寄存器，把采样值写入
  `K6UF` ACPI 表。WinPE 探测程序放大命令行字体，再显示固件采样和控制器状态。
  大字诊断产物为 `out/ufs-work/winpe-ufs-handoff.img`，其 WIM 禁用了 StorUFS。
  [SM8475 GCC 寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/clk/qcom/gcc-sm8450.c)
  [SMMU 寄存器定义](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu/arm-smmu.h)
- 实机大字版显示 `ACPI\QCOM24A5\0`，设备状态为 `CM_PROB_DISABLED_SERVICE`（32）。
  UFSHCI 版本为 `0x300`，`HCS=0x10f`，`HCE=1`，传输门铃为 0。
  APPS SMMU 的 `sCR0=0x00200406` 启用未匹配流故障，UFS 的 `SID 0xe0` 没有匹配项。
- 测试固件在 WinPE UFS 模式为 `SID 0xe0` 建立精确的 DMA 恒等映射。
  若 S2CR 拒绝原生直通，使用未被其他流占用且未启用转换的上下文 bank。
  [Linux Qualcomm SMMU 配置](https://github.com/torvalds/linux/blob/master/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c)

### 实机只读验收

2026-12-10，K60 通过 fastboot 临时启动 DMA 修复版，进入 ARM64 WinPE 命令提示符。
实机显示 SMMU 流 `0xe0` 有一个匹配项，`SMR=0x800000e0`，
`S2CR=0x0000004a`，即使用上下文 bank 74。StorUFS 控制器的 problem code 为 0。

WinPE 显示 `OfflineAll` 已启用且自动挂载已禁用。六个 UFS 逻辑盘均处于离线、
只读状态。逻辑扇区均为 4096 字节，全部查询到 GPT，并从 LBA 1 读出 GPT 头。

| 实机磁盘号 | 容量（字节） | GPT 条目数 | LBA 1 |
| --- | ---: | ---: | --- |
| PhysicalDrive0 | 508,773,269,504 | 37 | GPT 头 |
| PhysicalDrive1 | 16,777,216 | 5 | GPT 头 |
| PhysicalDrive2 | 16,777,216 | 5 | GPT 头 |
| PhysicalDrive3 | 33,554,432 | 5 | GPT 头 |
| PhysicalDrive4 | 2,923,429,888 | 76 | GPT 头 |
| PhysicalDrive5 | 33,554,432 | 6 | GPT 头 |

验收镜像为 `out/mondrian-winpe-ufs.img`，SHA-256 见
`out/mondrian-winpe-ufs.sha256`。该镜像的 WinPE BCD 启用
`nocrashautoreboot`。实测照片和 fastboot 日志分别位于
`out/ufs-work/k60-winpe-ufs-read.jpg` 和 `out/ufs-work/fastboot-winpe-ufs-dma.log`。
本次实测只执行临时启动和读取。

## UEFI 阶段只读 UFS

`MONDRIAN_UEFI_UFS=1` 生成独立的固件探测版。K60 的 MMIO 主控驱动复用 ABL
已启动的 UFS 链路，经 Mu 的 UfsPassThruDxe 枚举普通 LUN，再发布只读
`EFI_BLOCK_IO_PROTOCOL`。平台沿用 WinPE 验证过的 SID `0xe0` 映射。
主控驱动对缓存执行 DMA 同步，提交 UTP 请求前检查请求方向和只读指令白名单。
[EDK2 UFS 驱动堆栈](https://edk2.groups.io/g/devel/topic/questions_doubts_about_ufs/80141716)

Nothing Phone (2) 的同 SoC 参考固件在 UFS 交接时唤醒设备，见
`Binaries/pong/README.md` 的 UFSDxe 一节。K60 的探测版通过
`UfsHostControllerPlatform.h` 的 `SkipHceReenable` 和 `SkipLinkStartup`
保留实机可用的 HCE 与链路。该驱动使用模块专用的 IoMmuLibNull，
以便在使用 SEC 阶段恒等映射的固件上完成 DXE 调度。

探测版将 `UfsPassThruDxe` 加入 DXE 的 a priori 列表，在 BDS 连接 UFS 主控前
注册驱动绑定。K60 的 `K60-Ufs-Handoff.patch` 在验证 ABL 交接状态后直接访问已初始化的设备。
实机的 `READ CAPACITY` 返回 `02/04/02` 时，设备需要先恢复到活动电源状态。
参照 K60 内核，用无数据的 `START STOP UNIT` 向 UFS 设备 W-LUN `0xd0` 请求 `Active`。
主控仅允许这个电源命令、NOP、读取类 SCSI 命令和只读查询。查询使用 `DMA_NONE`，对应
`ufshcd_compose_devman_upiu()` 的 UTP 描述符。ABL 交接路径对普通 LUN 发出标准
`INQUIRY`，随后用 `READ CAPACITY` 确认容量和扇区大小，再发布只读磁盘句柄。
诊断页会提示绑定是否注册，并在探测失败时显示 UFS 日志。
[UEFI PI 1.9 DXE 调度顺序](https://uefi.org/specs/PI/1.9/V2_DXE_Dispatcher.html#the-a-priori-file)
[linux-mondrian UFS 查询描述符](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/ufs/core/ufshcd.c#L2917)
[linux-mondrian START STOP UNIT](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/ufs/core/ufshcd.c#L10058)
[linux-mondrian SCSI LUN 探测](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/scsi/scsi_scan.c#L646)

在已配置 Stuart 外部依赖的环境中，从仓库根目录构建并打包独立 fastboot 镜像。
`DeviceBuild.py` 会在构建 `MONDRIAN_UEFI_UFS=1` 时应用 `K60-Ufs-Handoff.patch`。

~~~sh
stuart_build -c Platforms/Xiaomi/mondrianPkg/DeviceBuild.py \
  TARGET=DEBUG FD_BASE=0xA7400000 FD_SIZE=0x300000 FD_BLOCKS=0x300 \
  DEVICE_MODEL=0 ENABLE_SECUREBOOT=0 MONDRIAN_UEFI_UFS=1

mkdir -p out/uefi-ufs
cat BootShim/BootShim.bin Build/mondrianUefiUfsPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd \
  | gzip -n -9 > out/uefi-ufs/kernel
cat Resources/DTBs/mondrian.dtb >> out/uefi-ufs/kernel
python3 Resources/Scripts/mkbootimg.py --header_version 4 \
  --kernel out/uefi-ufs/kernel --output out/uefi-ufs/mondrian-uefi-ufs-ro.img
fastboot boot out/uefi-ufs/mondrian-uefi-ufs-ro.img
~~~

本次 VMware 环境里的 Stuart 缺少 `mu_nasm` 外部依赖。实测镜像使用已有的
CLANGPDB 工具链直接运行 EDK II `build`。直接构建时，先在 `Mu_Basecore` 应用
`Resources/MuPatches/K60-Ufs-Handoff.patch`，然后传入同样的板级参数。

探测程序在 UEFI 中校验各 LUN 的主备 GPT 头和条目数组的 CRC32，再检查
主盘的 `userdata` 分区是否由 PartitionDxe 暴露为只读 Block I/O。

### 实机结果

2026-12-10，K60 通过 `fastboot boot` 临时启动后报告 `UFS LUNs: 6. GPT verified: 6.`
LUN 0–5 均为只读，逻辑块大小为 4096 字节，主备 GPT 的头和条目数组均通过 CRC32 校验。
六盘的容量与 GPT 条目数和前面的 WinPE 实测表一致。LUN 0 为 508,773,269,504 字节，
有 37 个分区。PartitionDxe 发布了 `userdata` 的只读分区句柄，范围为
4 KiB LBA `3115520–124212216`，与 Linux 下的只读布局一致。

验收镜像为 `out/uefi-ufs/mondrian-uefi-ufs-ro-inquiry-luns.img`，同目录保存了
对应的 `.sha256`、`fastboot-inquiry-luns.log` 和 `k60-uefi-ufs-gpt-success.jpg`。
实测只执行临时启动和读取。当前 GPT 中没有 ESP。

### 从 userdata 启动 BYDJ PE

2026-12-10，K60 从内置 UFS 的 `userdata` 启动到 BYDJ PE V0.0.3 ARM64 图形桌面。
此版本基于 Windows 10 22H2（19045.3803）。`userdata` 分区内的 FAT32 启动卷为 704 MiB，
使用 4096 字节逻辑扇区，包含官方模板的引导文件和完整的 `sources/boot.wim`。
实测前已按授权覆盖其中的 Debian Btrfs 卷。写入目标为 `userdata`，GPT 布局沿用原布局。
[BYDJ PE 官方发布](https://github.com/bydjpe-support/BYDJPE/releases/tag/20261112)

构建时同时启用 `MONDRIAN_WINPE=1` 和 `MONDRIAN_UEFI_UFS=1`，固件输出到
`Build/mondrianUefiUfsWinPePkg`。UEFI 以只读方式连接 LUN 0 的 `userdata`，直接加载
`\EFI\BOOT\BOOTAA64.EFI`。Windows Boot Manager 从该卷读取 WIM 并启动内存中的 PE。
此配置的 ACPI 表只提供基础启动所需的设备，UFS 保留在 UEFI 只读路径上。

已写入 PE 的 K60 可在 bootloader fastboot 中再次临时加载验收固件。

~~~sh
fastboot boot out/bydj-pe/mondrian-uefi-bydj-pe.img
~~~

`out/bydj-pe` 保存了 `k60-bydj-pe-desktop.jpg`、`fastboot-flash-userdata.log`、
`fastboot-boot-bydj-pe.log` 和两个镜像各自的 `.sha256` 校验文件。

### BYDJ PE V4.0.3 与 USB 主机

在 BYDJ PE 配置上加入 `MONDRIAN_WINPE_USB=1`，可将 DWC3 从 ABL 的设备模式
切换到 USB 2.0 主机模式。固件初始化 eUSB2 PHY，并使用 K60 设备树中的 UTMI 时钟选择
与 SID 0。USB DMA 就绪后发布 `PNP0D10` SSDT，由 PE 自带的 ARM64 xHCI 驱动接管。
Type-C VBUS 由板上的 PMIC 逻辑管理，固件通过 ADSP 的 UCSI 接口读取连接器状态。
[K60 USB 设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L114)
[SM8450 DWC3 资源](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L5606)

以下命令生成用于临时启动的固件镜像。PE 启动卷由已准备好的 `userdata` 提供。

~~~sh
stuart_build -c Platforms/Xiaomi/mondrianPkg/DeviceBuild.py \
  TARGET=DEBUG FD_BASE=0xA7400000 FD_SIZE=0x300000 FD_BLOCKS=0x300 \
  DEVICE_MODEL=0 ENABLE_SECUREBOOT=0 \
  MONDRIAN_WINPE=1 MONDRIAN_UEFI_UFS=1 MONDRIAN_WINPE_USB=1

mkdir -p out
cat BootShim/BootShim.bin Build/mondrianWinPeUsbPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd \
  | gzip -n -9 > out/mondrian-winpe-usb.kernel
cat Resources/DTBs/mondrian.dtb >> out/mondrian-winpe-usb.kernel
python3 Resources/Scripts/mkbootimg.py --header_version 4 \
  --kernel out/mondrian-winpe-usb.kernel --output out/mondrian-winpe-usb.img
fastboot boot out/mondrian-winpe-usb.img
~~~

2026-12-10，K60 从 `boot_b` 中的 OTG 固件启动到 BYDJ PE V4.0.3 桌面。该 PE
基于 Windows 11 26H1 ARM64（28000.1450），位于 `userdata` 中使用 4096 字节逻辑
扇区的 FAT32 卷上。官方发布包的 SHA-256、WIM 完整性和卷内启动文件均已校验。
键盘输入、鼠标移动与点击、U 盘读取以及 VBUS 供电仍待实机验证。
[BYDJ PE 官方发布](https://github.com/bydjpe-support/BYDJPE/releases/tag/20261112)

### UEFI 启动项菜单

WinPE 固件开机直接显示 Mu/EDK II 的原生 **Boot Manager**，5 秒内没有按键时自动启动
**BYDJ PE**。菜单内按音量加减选项并暂停倒计时，按电源键确认。
K60 竖屏上的选择框等比例放大并居中，以便直接阅读和拍摄。
默认启动失败时可继续选择。设置了一次性 `BootNext` 时，由标准 UEFI BDS 处理。

除普通 UEFI 启动项外，菜单提供 **Power off**、**Restart** 和 **Reboot to Fastboot**。
进入 Fastboot 使用 PMK8350 的启动原因字段，写入后校验，再执行冷重启。
启用 `MONDRIAN_UEFI_UFS=1` 时，**UFS diagnostics (read-only)** 可检查六个 LUN 的 GPT，按电源键返回。
[K60 启动原因设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/pmk8350.dtsi#L17)

### U 盘启动

启用 `MONDRIAN_WINPE_USB=1` 时，可通过 OTG 接入 U 盘并选择 **Rescan USB storage**。
固件连接 xHCI、USB 总线和大容量存储驱动，原生 Boot Manager 随后刷新启动项。
在可读的 FAT 卷中发现 `\EFI\BOOT\BOOTAA64.EFI` 后，菜单会出现 **USB boot** 项。
使用 Ventoy 时也应准备 ARM64 入口。扫描页显示 xHCI 根端口状态、已枚举的 USB 接口和磁盘数。
扫描失败后，音量加显示 USB 驱动日志，音量减显示 ADSP 详情，电源键返回菜单。
2026-12-10，K60 已从 `boot_b` 显示放大的原生菜单，并通过 **Reboot to Fastboot**
回到 bootloader fastboot，普通重启也已验证。关机待验证。

2026-12-11，`boot_b` 上的固件 `62e9653` 已实测将 USB 扫描文字按内容宽度放大并居中，
电源键可返回原生菜单。扫描报告 `No Media`，两个端口均显示 `no device`。
该版进入 ADSP 详情后卡住。2026-12-12，`bf491fa` 已实测放大详情，电源键可返回菜单。
详情报告 `Shared memory: Success`、`SMP2P RX/TX: 0/0`、`slave-kernel: Not Found`。
GLINK 描述符、发送队列、接收队列为 `32/16384/0` 字节，两个 modem 分区均有文件系统句柄。

实测的 Ventoy `VTOYEFI` 分区含 ARM64 `BOOTAA64.EFI`。K60 的 xHCI 已启动，两个根端口
报告 `PORTSC=000002A0`，电源位为 1、连接位为 0，USB 存储枚举为 0。
同一个 OTG 转接头接鼠标时指示灯不亮，读卡器保持接入重启后仍报告 `No Media`。
固件 `a53d296` 实测在主 SPMI 仲裁器上找不到 PM8350B 的 `315`、`313` 和 `311` 三个 PPID。
板级内核 `linux-mondrian`（`5655859`）由 remoteproc 通过 PAS 1 加载
`qcom/mondrian/adsp.mdt`。PMIC GLINK 等待 `PMIC_RTR_ADSP_APPS` 和
`msm/adsp/charger_pd` 就绪，再由 UCSI 依据连接器状态通知 DWC3 切换数据角色。
[K60 Type-C 连接器](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian.dts#L43) ·
[PMIC GLINK](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/soc/qcom/pmic_glink.c#L213) ·
[UCSI 数据角色](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/usb/typec/ucsi/ucsi.c#L1329)

Linux 配置 DWC3 使用 USB 2.0 High-Speed 和 UTMI 时钟。eUSB2 PHY 通过 I²C 5 上的
PTN3222 中继器连接 USB-C。驱动开启中继器的本地电源，然后释放 PM8350C GPIO7 上的复位。
[USB PHY 与 PTN3222](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L114) ·
[PTN3222 驱动](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/phy/phy-nxp-ptn3222.c#L23)

`104f82a` 在手动 USB 重扫时按 GPT 的活动槽选择 modem 分区，只读加载
`\image\adsp.mdt` 及其分段。按 K60 的预留区、AOSS、RPMh 和 SMP2P 配置调用 PAS 1
验签启动，再等待 `slave-kernel` 的 ready 位。
[同 SoC 的 ADSP 启动顺序](https://github.com/AGXMX666/UniXNU-pong/blob/ffdad781cb16b42a1fb5c984f77998253b821d8c/drivers/PongPower/PongAdsp.cpp#L522) ·
[K60 ADSP 预留区](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-memory.dtsi#L40) ·
[Ventoy 支持的 UEFI 架构](https://ventoy.net/en/faq.html)

2026-12-12，按原厂配置改用 RPMh 活动槽 TCS 0–2 后，实机从 `modem_b` 启动 ADSP，
SMP2P RX/TX 为 `340/340` 字节，`slave-kernel=00000006`，GLINK 描述符/TX/RX 为
`32/16384/16384` 字节。`35266b5` 在实机读到了 UCSI 1.0。拔插转接头重扫时报告
`sink, partner 0`。保持读卡器连接后重启，报告 `source, partner 2`，端口 1 的
`PORTSC=00000E03` 表明 USB 2.0 高速端口已连接并启用。此时仍显示 `USB disks: 0`。

测试读卡器为 Genesys Logic `05e3:0764`，使用 Bulk-Only Transport。在 VMware 中只读
核对到两个 LUN，其中一个有 59.5 GiB 卡，卡上的 32 MiB FAT `VTOYEFI` 含 ARM64
`\EFI\BOOT\BOOTAA64.EFI`。

`40962b4` 的 USB 配置应用 `K60-Dwc3-Event-Ring.patch`。DWC3 的事件环段表基址
`ERSTBA` 按 K60 Linux 的顺序先写高 32 位，再写低 32 位。重扫通过 MMIO 读取 `PORTSC`，
避免诊断清除 USB 总线驱动需要的端口变化位。镜像已通过构建、打包校验并写入 `boot_b`。
[K60 Linux DWC3 主机配置](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/usb/dwc3/host.c#L169) ·
[K60 Linux xHCI 事件环](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/usb/host/xhci-mem.c#L2348) ·
[DWC3 寄存器限制](https://lkml.iu.edu/2406.1/01195.html)

`40962b4` 实机日志中，读卡器和接在同一 OTG 转接头上的另一只 SanDisk Ventoy U 盘
均在分配 USB 地址时返回 xHCI 完成码 4（USB Transaction Error）。
`out/native-boot-manager` 保存了两张日志照片。

后续测试版在切换角色前复位 DWC3 设备侧状态，并通过 PM8350C GPIO7 复位 PTN3222。
`K60-Dwc3-Reset-Recovery.patch` 将端口复位后的恢复时间设为 Linux 默认的 50 ms。
[QcomDwc3 的 SM8475 角色切换](https://github.com/UniXNU/QcomDwc3/blob/f5edd26d8c539a4faff2c6de151ba4a3c8796bde/QcomDwc3.cpp#L665-L683) ·
[K60 PTN3222 复位引脚配置](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L157) ·
[Linux USB 复位恢复时间](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/usb/core/hub.c#L3171)

`3d7ba31` 的实机读卡器重启测试仍显示 UCSI `source, partner 2`、`PORTSC=00000E03`、
`USB interfaces: 0` 和地址分配完成码 4。内置 BYDJ PE 复测进入桌面，鼠标未响应。
`c8ee957` 在 DWC3 切换主机前按 19.2 MHz 参考时钟配置集成 eUSB2 PHY，扫描页持续显示
PHY 和 PTN3222 复位结果。该版已写入 `boot_b`。
[K60 eUSB2 PHY 初始化](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/phy/phy-snps-eusb2.c#L366) ·
[SM8450 RPMh 时钟分频](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/clk/qcom/clk-rpmh.c#L648)

`c8ee957` 实机保持读卡器接入重启后，`eUSB2 PHY` 为 `Success`，`PTN3222 reset` 报告
`Not Ready`。固件识别到 `05E3:0764` 的一个 USB 接口，枚举两个 LUN，其中一个有介质，
并找到一个 ARM64 EFI 启动项。扫描结果为 `Success`，用户在原生 Boot Manager 选择
`USB boot` 后确认进入了 ARM64 Ventoy 菜单。

用同一版固件换接鼠标后，用户确认内置 BYDJ PE V4.0.3 进入桌面并能移动鼠标。
验收镜像、SHA-256 校验文件、fastboot 日志和 `k60-usb-eusb2-scan-success.jpg` 位于
`out/native-boot-manager`。

### BYDJ PE 桌面性能实验

以已启动 Ventoy 的 `c8ee957` 为对照，保留 1440×3200 帧缓冲、原生菜单、UFS 和
USB 初始化。直进 PE 或在 PE 中重新连接鼠标仍可能无响应，测试时保持鼠标连接，
先在原生菜单执行 `Rescan USB storage`，然后选 `BYDJ PE`。

在上述 USB 配置的 `stuart_build` 命令加 `MONDRIAN_WINPE_CPUS=8`，
打包时从相应目录取固件。使用 BaseTools 时给参数加 `-D`。
省略该参数仍构建单核版，其他配置见下表。

| 核数 | DSDT 和 MADT 的 UID | `Build/` 下的 USB 配置目录 |
| --- | --- | --- |
| 1 | 0 | `mondrianWinPeUsbPkg` |
| 2 | 0、1 | `mondrianWinPeUsb2CpuPkg` |
| 4 | 0 至 3 | `mondrianWinPeUsb4CpuPkg` |
| 8 | 0 至 7 | `{{SECRET_inf7d4p0}}` |

单核、双核和四核只用第一个频域。八核配置按
[K60 的设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L55)
第 55–245 行枚举全部核心。按 `Silicium-ACPI` 的
`Silicon/Qualcomm/Palima/Decompiled/APIC.dsl` 第 27–209 行，CPU0 至 CPU3
能效等级为 0，CPU4 至 CPU6 为 1，CPU7 为 2。启动核 CPU0 排在第一项。
各核 MPIDR 间隔为 `0x100`，[GICR](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L5245)
从 `0x17180000` 起间隔 `0x40000`。Palima 的 `Decompiled/FACP.dsl` 第 99–100 行
指定 PSCI 使用 SMC。多核配置按 MADT 修订版 5 使用 80 字节 GICC，
单核保留实测过的 82 字节条目。没有改频率或电压。UniXNU-pong 的
`drivers/ArmCpu/PongCpuPolicy.h` 第 2–4 行记录了同 SoC 的分组，未找到
该项目启动多核 WinPE 的先行实现。

2026-12-12 离线检查从 Android v4 镜像解压固件并读回 ACPI 表，用
`acpiexec` 求值各核的 `_HID`、`_UID` 和 `_STA`，与 GICC 逐一核对。
八核版的 DSDT 和 MADT 各有 8 个启用的处理器条目。FVMAIN 中 52 个 EFI 模块的
可执行节与 `c8ee957` 一致。重新构建的单核、双核、四核 DSDT 和 MADT 与加入
八核配置前逐字节一致，3、7、9 核配置被拒绝。

#### 完整 BYDJ PE V4.0.3 的八核测试

`fadee65` 的 `out/winpe-performance/k60-winpe-8cpu.img` 为 496 KiB 固件，
不带 ramdisk。沿用 `userdata` 上的 BYDJ PE V4.0.3 ARM64，未改 BCD、启动脚本、
驱动或视觉效果。原始 WIM 和 FAT 卷备份的 SHA-256 均通过核对。

2026-12-12，第一次 `fastboot boot` 传输成功，ABL 在加载时返回 `Not Found`。
B 槽报告 `slot-successful: no`、`slot-retry-count: 0`。经授权执行一次
`fastboot set_active b`，仍使用 B 槽，重试计数恢复为 7。同一镜像再次执行
`fastboot boot` 返回 `Booting OKAY`。此操作只更新了槽位启动元数据，
未刷写 `boot_b` 或 `userdata`。重试计数的处理见
[Android A/B 启动说明](https://source.android.com/docs/core/architecture/bootloader/updating)。
临时启动时不要在菜单选 `Restart`，重启会退出本次临时固件。

实机已进入完整的 BYDJ PE V4.0.3。任务管理器显示 8 个内核、8 个逻辑处理器和
8 张使用率图，内存占用为 2.0/5.4 GB。截图中的“插槽 8”与单 SoC 不一致，
处理器封装拓扑仍需单独核对。用户确认 PE 桌面可以热拔插 OTG。进入 PE 前
仍需在 UEFI 菜单手动扫描，尚未验证跳过扫描时的热插拔。未进行性能计时。

#### 八核固件的菜单自动扫描实验

`f26fbfd` 在 K60 原生菜单第一次读取启动项前启动 ADSP、UCSI 和 xHCI，沿用手动
扫描的硬件初始化。按音量键取消 5 秒自动启动后，菜单仍每 500 毫秒检查 USB 介质。
定时器只唤醒菜单主循环。新接入读卡器时逐个检查物理 LUN，空槽不会被持续读取。
介质、分区或文件系统状态变化时刷新启动项，保留原来的选中项。当前选中的 U 盘
被移除时回到第一项。仅更换插在读卡器里的卡、控制器初始化失败等情况仍可手动
选择 `Rescan USB storage`。进入 PE 后菜单不再轮询。

实现参考 Mu_Basecore `6f805f26a4` 的 `MdeModulePkg/Bus/Usb/UsbBusDxe/UsbHub.c`
第 975–1012 行和 `UsbEnumer.c` 第 290、1153–1182 行，由 USB 总线驱动轮询和
连接子设备。`MdeModulePkg/Library/UefiBootManagerLib/BmBoot.c` 第 2010–2019、
2588–2632 行说明 ReadyToBoot 的触发时机和自动启动项的更新。连接器通知参考
linux-mondrian `5655859` 的 `drivers/usb/typec/ucsi/ucsi_glink.c` 第 298–311、
332–346 行与 `ucsi.c` 第 40–63 行。GLINK 回调标记待处理的通知，退出回调后
再读取 CCI 和确认连接器变化。在 UniXNU-pong 未找到同款 Windows 菜单实现。

2026-12-12 离线核对 `out/winpe-performance/usb-auto/k60-winpe-8cpu.img`。
与实测过的八核固件相比，四张基础 ACPI 表一致，52 个 EFI 模块中仅
`MondrianWinPeUsbDxe` 和 `BootManagerMenuApp` 的可执行节变化。主机模拟通过
双 LUN、拔盘、句柄重排、延迟挂载、连接器通知和重复菜单刷新测试。
实机验证时，进入菜单后按音量键暂停，插入 Ventoy 读卡器，观察 `USB boot` 能否
自动出现、拔盘后能否消失。再测试跳过手动扫描直接进入内置 PE 时鼠标是否可用。

#### 黑屏后无法唤醒的对照测试

用户报告一段时间后屏幕变黑，电源键无法唤醒，OTG 无响应。尚未记录发生时间，
不能据此认定系统已休眠。原版 `Program Files\StartAllBack\WinPE initialization.ps1`
第 78 行导入配置，第 79 行启动 Explorer。`StartAllBack.reg` 第 393–399 行
将平衡、高性能两套计划的交流和电池
[VIDEOIDLE](https://learn.microsoft.com/en-us/windows-hardware/customize/power-settings/display-settings-display-idle-timeout)
都设为 300 秒。`StartUp.cmd` 第 35 行选用高性能。Palima 的
`Decompiled/FACP.dsl` 第 87–88 行声明低功耗 S0 空闲能力，但当前 WinPE DSDT
没有电源键唤醒设备。低功耗状态及唤醒路径仍需实测。

在已运行的完整 PE 中，可直接设置当前电源计划。[powercfg /change](https://learn.microsoft.com/en-us/windows-hardware/design/device-experiences/powercfg-command-line-options#change-or-x)
的时间单位是分钟。以下两条命令分别修改交流和电池供电时的熄屏时间。

~~~bat
powercfg /change monitor-timeout-ac 1
powercfg /change monitor-timeout-dc 1
~~~

保留同一固件、PE 和鼠标，先保存工作。移动一次鼠标，从最后一次输入开始计时。
空闲约 1 分钟后如果黑屏，先移动和单击鼠标，再短按电源键，记录能否恢复显示、
指针能否移动及鼠标灯状态。将两条命令的参数都改为 `0` 可以暂停定时熄屏，
再空闲 10 分钟观察。改为 `5` 恢复原值。保持常亮会增加耗电。
如果黑屏时间随设置变化，可以进一步排查显示关闭后的唤醒路径，仍需另查系统电源状态。

没有键盘时也可从 Ventoy 选择独立 ISO。以下命令使用 Python 3.11、wimlib 和
xorriso，从本地原件分别生成 1 分钟版和常亮版。

~~~sh
python3 scripts/build-winpe-display-test.py --media out/bydj-pe-v4.0.3/media \
  --idle-seconds 60 --output out/winpe-performance/display-60s
python3 scripts/build-winpe-display-test.py --media out/bydj-pe-v4.0.3/media \
  --output out/winpe-performance/display-on
~~~

2026-12-12 分别从 `K60-BYDJ-PE-Full-Display60s.iso` 和
`K60-BYDJ-PE-Full-DisplayOn.iso` 读回 WIM，核对原版 11607 条路径及文件流哈希。
两份完整 PE 都只改变了 `StartAllBack.reg` 第 394、395、398、399 行的值，
分别改为 `0x3c` 和 `0`。未调整系统睡眠、USB 省电和驱动。
1 分钟版已通过 UEFI 引导目录及 WIM 完整性检查。

#### 八核自动扫描与 1 分钟熄屏版写入记录

2026-12-12，经用户指定，将完整 1 分钟版 PE 和八核自动扫描固件分别写入
`userdata` 和 `boot_b`。本次沿用原版 960 MiB FAT32 卷的 4096 字节逻辑扇区、
4096 字节簇、卷标和卷序列号。写入前对本地镜像运行 `fsck.fat -n` 并读回
全部 27 个文件，与原版相比仅 `sources/boot.wim` 内容改变。ARM64 引导程序、
BCD 和 `boot.sdi` 均保持一致。

| 分区 | `out/winpe-performance/` 下的镜像 | SHA-256 |
| --- | --- | --- |
| `userdata` | `display-60s/k60-bydj-pe-v4.0.3-display60s-userdata.fat` | `4a1d9874d58368a5491a9925b88b2410aefa64ea964477d6718a8c38ecc4c7c8` |
| `boot_b` | `usb-auto/k60-winpe-8cpu.img`（`f26fbfd`） | `c7bf8b7768cdd9404feae3568b481ef461c4b4f7ed43237668015affb9e231c0` |

设备为 `mondrian`，bootloader Fastboot，解锁状态。两次写入前及重启前均为 B 槽，
重试次数 7，`slot-unbootable:b=no`，`slot-successful:b=no`。本次没有执行切槽、
重置计数或 A 槽写入。Fastboot 提示跳过复制 `userdata` 的 AVB 尾部，与此前的
原版 PE 日志相同。两段 `userdata`、单段 `boot_b` 和重启均返回 `OKAY`。
设备不支持 Fastboot `fetch`，未从实机读回分区。日志在
`out/winpe-performance/usb-auto/install-display-60s/`。

#### Type-C 重插与常亮版实测

`f26fbfd` 带 Ventoy 读卡器重启后自动出现 `USB boot`。只拔插 USB-A 端会恢复，
后插或重新连接整个 Type-C 转接头时手动扫描仍失败。两次照片均显示
`UCSI 0100: source, partner 2`，两个端口都为 `PORTSC=000002A0`，USB 接口数为 0。
该值的端口电源位为 1，连接位为 0。尚无物理 VBUS 电压测量。
用户报告此时内置 PE 也无法使用 OTG，桌面加载完成约 1 分钟后黑屏，与
`VIDEOIDLE=60` 吻合。没有采集系统睡眠状态。

`d778215` 根据连接器的对端类型决定何时首次绑定主机。仅在空闲时补查漏掉的
连接器通知。新接入后先让总线枚举一个菜单周期，若所有根端口仍为通电的
RxDetect 状态且没有连接、复位、过流或待处理变化，才请求驱动停止。
确认 USB 主机协议已卸载后重新初始化 PHY，沿用已有的 DMA 映射和控制器句柄。
手动扫描可显示 `OTG host restarts`。此恢复流程只在 UEFI 阶段运行。

参考 linux-mondrian `5655859` 的 `drivers/usb/typec/ucsi/ucsi.h` 第 353–366、
397–400 行和 `ucsi.c` 第 1329–1348、1445–1502 行，以及 Mu_Basecore
`6f805f26a4` 的 `MdeModulePkg/Bus/Pci/XhciDxe/XhciReg.h` 第 220–233 行、
`Xhci.c` 第 2241–2289 行和 `MdeModulePkg/Bus/Usb/UsbBusDxe/UsbBus.c`
第 1571–1624 行。UniXNU-pong `ffdad78` 的 `docs/USB-LOGGING-PLAN.zh.md`
第 7、29–37 行讨论设备端日志，未找到对应的 UEFI 主机重插实现。

离线比较 `f26fbfd` 与 `d778215`，基础 ACPI 表相同，52 个 EFI 模块中仅
`MondrianWinPeUsbDxe` 的可执行节改变。主机模拟覆盖延迟绑定、重复通知、
拒绝断开、PHY 错误、手动重试和非空闲端口保护。常亮版的 FAT32 镜像已读回
27 个文件，四个熄屏值均为 0，未更改系统睡眠和 USB 省电策略。

2026-12-12，经用户确认将以下镜像写入手机。相对路径均从
`out/winpe-performance/` 起算。

| 分区 | 镜像 | SHA-256 |
| --- | --- | --- |
| `boot_b` | `usb-attach/k60-winpe-8cpu.img` | `a23598dc7acac8136f4001bc83705d10825369c109f90ed3addff44ca650904c` |
| `userdata` | `display-on/k60-bydj-pe-v4.0.3-display-on-userdata.fat` | `f1c21837e665e4cd4ad061b8aa913a1419db6f85021d1f20fbf79a87083770bf` |

两段 `userdata`、一段 `boot_b` 和重启均返回 `OKAY`。Fastboot 提示跳过
`userdata` 的 AVB 尾部复制。写入 `boot_b` 前后，B 槽重试次数从 4 变为 7，
没有执行 `set_active`，未写 A 槽。该设备不支持 Fastboot `fetch`，哈希来自本地镜像。
日志见 `usb-attach/install-display-on/`。

用户确认新固件进菜单后插入 Ventoy 读卡器、再拔插整个 Type-C 转接头，
两次均能自动识别并显示 `USB boot`。本轮未从此项继续进入 Ventoy。

在大菜单换上鼠标，跳过手动扫描直接启动常亮版 BYDJ PE。用户确认桌面指针初始
可以移动。拔插整个 Type-C 转接头后，鼠标灯不亮、指针失效，桌面时钟继续走。
此次空闲观察时屏幕保持亮着。重启再直接进 PE，保留转接头只拔插鼠标的 USB-A
插头，指针可以恢复。UEFI 的端口恢复逻辑只在菜单中执行。此问题在亮屏时即可复现，
单凭鼠标灯状态无法确定是 VBUS 断电还是 USB 设备未完成枚举。

#### 内置 PE 的 Type-C 通知交接实验

常亮版 WIM 含 `USBXHCI.SYS` 和 `UcmUcsiAcpiClient.sys`。其中
`Windows/INF/ucmucsiacpiclient.inf` 第 33–34 行匹配 `ACPI\USBC000` 和
`ACPI\PNP0CA0`。`Platforms/Xiaomi/mondrian/WinPeUsb.asl` 第 6–18 行只发布
`PNP0D10` 主机控制器。当前 PE 没有接入菜单使用的 PMIC GLINK 传输。
[Windows UCSI 传输要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/ucsi)

为检验无人确认的连接器事件是否影响下一次插入，`f0aac84` 在菜单选择的启动项编号
和标题都匹配内置 BYDJ PE 时，将通知缩减为命令完成和错误，再读取连接器 1 状态，
确认此前已到达的变化。交接不请求角色交换，不强制 VBUS，也不复位主机或 PPM。
若加载器返回菜单，恢复原通知并重新检查对端。倒计时和手选使用相同的交接入口。
USB boot、手动扫描和诊断不走此入口。屏幕会显示约 1 秒 `K60 UCSI handoff`，
此处的 `Success` 只表示固件命令完成。

参考 linux-mondrian `5655859` 的 `drivers/usb/typec/ucsi/ucsi.c` 第 115–126、
1462–1469、2097–2100、2376–2388 行和 `ucsi.h` 第 156–176 行。
Mu_Basecore `6f805f26a4` 的 `MdeModulePkg/Library/UefiBootManagerLib/BmBoot.c`
第 2010–2019 行在启动诊断程序时也会发出 ReadyToBoot，故本次在调用
`EfiBootManagerBoot` 前区分启动项。UniXNU-pong `ffdad78` 的
`docs/USB-LOGGING-PLAN.zh.md` 第 29–37 行未提供对应的 Windows 主机交接实现。
[UCSI 规范第 4.5.4–4.5.5 节](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/usb-type-c-ucsi-spec.pdf#page=24)

测试镜像为 `out/winpe-performance/usb-handoff/k60-winpe-8cpu.img`，SHA-256
`9603ffffb259ee080959a42800057d8c519e772175db75194f3f31de1e2f6b65`。
与 `d778215` 比较，基础 ACPI 表一致，52 个 EFI 模块里仅启动菜单与 USB 驱动的
可执行节变化。主机模拟验证了通知掩码、连接器确认、启动项匹配、超时后继续引导和
加载器返回时恢复监听。测试日志位于镜像目录的 `8cpu/`。

2026-12-12，用户授权临时启动。启动前当前槽为 B，剩余重试次数为 5。
`fastboot boot` 传输和启动均返回 `OKAY`。本轮未切槽，未写入分区，
沿用手机上的完整常亮版 PE。

用户报告启动时未看到报错，未记录交接状态行的具体文字。进入桌面后，连续两次
拔下整个 Type-C 转接头并插回，鼠标指针两次均能恢复移动。此前同一份 PE 配合
`d778215` 只能恢复 USB-A 端拔插。此次验证覆盖这只鼠标和转接头，未采集 VBUS
电压或 PE 运行时的 GLINK 消息，无法据此确定底层故障原因。

#### 交接版固件写入记录

2026-12-12，临时启动验证后，用户指定仅更新 `boot_b`。写入前确认只有一台
`mondrian` 处于 bootloader Fastboot，活动槽为 B，设备已解锁且电量检查通过。
使用上一节实测的同一份 496 KiB 镜像，本地文件在写入前后均通过 SHA-256 校验。
Fastboot 对发送、写入 `boot_b` 和重启均返回 `OKAY`。未写 A 槽或 `userdata`，
未执行 `set_active`。设备不支持 `fetch`，未从手机回读分区。

写入前后均为 B 槽，`slot-retry-count:b` 从 5 恢复为 7，`slot-successful:b` 为
`no`。这是重启前的读数。后续反复启动可能消耗重试次数，进入 Fastboot 后应重新查询。
[Android A/B 启动流程](https://source.android.com/docs/core/architecture/bootloader/updating)
与本地日志 `out/winpe-performance/usb-handoff/install-boot-b/` 可用于核对。

从分区重启后，用户确认 UEFI 菜单后插 Ventoy 读卡器和重插整个转接头均自动
出现 `USB boot`。换上鼠标直接进入 PE，初始能移动，整头重插后失效。
另一次重启时先不接 OTG，进入菜单才接鼠标，跳过读卡器和手动扫描，
进 PE 首次整头重插即失效、灯不亮。此次未取得空闲两分钟后的独立测试结果。
同一镜像临时启动时的两次成功未能在写入后复现，暂不能认定交接改动解决了问题。

#### eUSB2 PHY 参考时钟对照

原厂 `mondrian-stock.dts` 的第 719–721 行给出 Cape GCC 基址 `0x00100000`。
第 18158–18159 行为控制器的 `xo` 指定 GCC 时钟 175，第 18218–18219 行为
eUSB2 PHY 的 `ref_clk` 指定时钟 31。两者属于不同的时钟分支。
设备树副本在 `out/usb-otg/reference/`。

小米内核 `989b27a` 的
[时钟编号](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/989b27aa8391a2ede9b067b53877c4c3343955fe/include/dt-bindings/clock/qcom%2Cgcc-waipio.h#L43)
与同文件第 187 行对应上述两个时钟。
[GCC 驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/989b27aa8391a2ede9b067b53877c4c3343955fe/drivers/clk/qcom/gcc-waipio.c#L2044-L2055)
第 2044–2055、3583–3594、3983–3984 行分别给出寄存器偏移和 Cape 匹配项。
同目录 `clk-branch.c` 第 47–68 行检查时钟状态。
[原厂 eUSB2 驱动](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/989b27aa8391a2ede9b067b53877c4c3343955fe/drivers/usb/phy/phy-msm-snps-eusb2.c#L797-L811)
第 205–225、797–811 行在启动 PHY 时开启参考时钟，并在主机总线挂起时
保留参考时钟以检测恢复信号。UniXNU-pong 中没有找到同款 PE 交接实现。

`04eb919` 在原有的 `0x0019C010` 之外，增加对 `0x0019C00C` 的时钟请求。
手动扫描和启动内置 PE 时的 `eUSB2 ref` 依次显示第一次准备 USB 时钟前的读数
与当前读数，重扫时保留首次读数。位 0 表示使能请求，位 31 表示时钟关闭。
这些值只反映 UEFI 期间的状态，不能用来断定 Windows 接管后的时钟或 VBUS 状态。

镜像 `out/winpe-performance/usb-refclk/k60-winpe-8cpu.img` 的 SHA-256 为
`b563f893ea122525ca14c450b866ae8497522023ca99be2d04f0db0c4ad26f3d`。
与 `f0aac84` 的基础 ACPI 表相比无变化，52 个 EFI 模块中仅 USB 驱动的可执行节
改变。主机模拟覆盖两路时钟的独立地址、电源和复位检查、重复使能、初值保留及
超时退出。离线验证日志见 `out/winpe-performance/usb-refclk/8cpu/`。

2026-12-12，用户授权只更新 `boot_b` 并重启。时钟版写入前后均为 B 槽，
重试次数由 5 变为 7，重启前的 `slot-successful:b` 为 `no`。发送、写入和
重启均返回 `OKAY`，本地镜像校验通过，设备不支持 Fastboot 分区回读。
未写入 `userdata` 或 A 槽，未切槽。日志位于
`out/winpe-performance/usb-refclk/install-boot-b/`。

进入 PE 后，用户首次重插整个 Type-C 转接头时鼠标即失效、灯不亮。保持转接头不动，
再拔插 USB-A 端也未恢复，桌面时钟继续走。未看清 `eUSB2 ref` 数值。补上参考时钟
请求仍不足以恢复重插，不能据此判断该时钟在进入固件前是否关闭。
在同一次故障中换用带灯转接头，用户观察到转接头的指示灯亮，接上鼠标仍没有反应。
这给出了供电迹象，仍缺少带载电压和 Windows 端口状态。

#### PE 桌面 USB 端口监测

`07fc42b` 添加 ARM64 桌面工具。它在 Windows 内每轮读取 `ACPI\PNP0D10`
设备状态和集线器端口信息，等待 500 毫秒再开始下一轮。当前状态最多显示 12 行，
下方保留最近 9 行变化。采样间隔之内的瞬时变化可能漏记。程序只在内存中保存结果，
不下发端口复位、控制器重启或电源管理命令。

使用 LLVM 19、LLD 和 MinGW-w64 头文件构建。

~~~sh
export MINGW_HEADERS="$PWD/out/winpe-performance/tools/usr/share/mingw-w64/include"
bash scripts/build-winpe-usb-ports.sh out/winpe-performance/usb-ports
(cd out/winpe-performance/usb-ports && sha256sum -c SHA256SUMS)
~~~

1. 在 PE 桌面同时接入鼠标和存有工具的 U 盘，双击 `K60-USB\START.cmd`。
   脚本仅在系统盘为 `X:` 时把程序复制到内存盘的临时目录，再从那里启动。
2. 看到采样计数递增后，关闭 U 盘窗口，安全弹出并拔掉 U 盘。保留鼠标和集线器。
3. 拍下监测窗口。拔掉整个 Type-C 转接头，等 3 秒插回，等 8 秒再拍一次。
   记录 xHCI 状态和问题码、原先连接集线器的根端口，以及鼠标所在外接端口的变化。

| 观察 | 可以确认的范围 |
| --- | --- |
| 根端口持续未连接 | Windows 集线器驱动未报告连接，仍需区分数据链路、供电和控制器状态 |
| 枚举失败 | 已检测到连接，设备枚举未完成 |
| 根端口显示集线器 | 检查外接端口是否出现鼠标的 VID/PID 和配置号 |
| 查询失败或采样停止 | 检查错误码与时间，不能视作 USB 端口没有设备 |

查询方法参考微软 [USBView 的集线器查询](https://github.com/microsoft/Windows-driver-samples/blob/0250f5db3ef51843d27570c83dc59acd1c1b14b8/usb/usbview/enum.c#L751-L782)
和[逐端口读取](https://github.com/microsoft/Windows-driver-samples/blob/0250f5db3ef51843d27570c83dc59acd1c1b14b8/usb/usbview/enum.c#L1135-L1144)。
状态映射依据 [USB_CONNECTION_STATUS](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/usbioctl/ne-usbioctl-_usb_connection_status)。
UniXNU-pong 的设备端日志方案不涉及 WinPE 端口查询。

2026-12-12，从常亮版 WIM 读出 6 个系统 DLL，核对了工具的 48 个函数导入。
主机模拟覆盖端口状态、短应答、查询错误、1500 次变化和记录条数上限。
经用户授权，只在 SanDisk 的 Ventoy 数据分区新建 `K60-USB` 并放入两个文件。
卸载后只读重挂，核对两个文件的 SHA-256，再次卸载。未挂载 `VTOYEFI`。

| 文件 | SHA-256 |
| --- | --- |
| `K60-USB.exe` | `6ed3176e81ba0810c3aa1c2be09205d09495191b3f61a5f4adfc370b80bb6bf9` |
| `START.cmd` | `e3ef41f0fcb6b65da62cc6828ae46c9a70be6ea6454773907cd2788525fa77df` |

2026-12-12，用户提供同一次运行中拔插前后的两张照片，使用 `04eb919` 和完整常亮版 PE。
本地副本位于 `out/winpe-performance/usb-ports/hardware/`，未提交照片。

| 程序时间 | 监测结果 |
| --- | --- |
| 85 秒，采样 167 | 根 P1 为集线器 `05E3:0610`。外接 P1 为 `18F8:1286`，P3 为 `0781:5591`。三个设备均为配置 1 |
| 94 秒，历史记录 | 设备列表缩短。根 P1 一度显示 `0000:0000`、配置 0，未获得有效的设备标识 |
| 96 秒，历史记录 | 根 P1 变为未连接 |
| 119 秒，采样 234 | 两个根端口都显示未连接，没有出现新的集线器连接记录 |

两张照片的 xHCI 设备节点状态均为 `0180000A`，界面显示运行中、问题码 0。
该值来自 [CM_Get_DevNode_Status](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_get_devnode_status)，
并非控制器的 USBSTS 寄存器。未设置 `DN_HAS_PROBLEM` 时不解释问题码输出。
根 P2 在拔插前已经空闲。记录显示 Windows 观察到了原集线器断开，后续采样中
未见其恢复，也未记录枚举失败。无法从照片确定物理插回时刻、带载电压或 PHY 状态。

#### PE 单次重启 USB 控制器测试

`e24774e` 增加独立的 `--recheck` 构建选项，默认构建仍为只读监测器。
目的是检验 PE 中重新启动当前 xHCI 设备能否使根 P1 重新报告集线器。
没有在 UniXNU-pong 找到同款 WinPE 主机恢复实现。其
`docs/USB-LOGGING-PLAN.zh.md` 第 7、29–37 行涉及设备端日志。
程序使用 [CM_Get_Parent](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_get_parent)
核对根集线器的父节点。若能读取 [Windows 设备电源数据](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/devpkey-device-powerdata)，
还会显示 xHCI 最近电源状态。该值不能代替 VBUS 电压测量。

1. 连接原集线器、鼠标和 SanDisk，在完整常亮版 PE 中双击 `K60-CHECK2\START.cmd`。
   程序复制到 `X:\Windows\Temp` 后启动，默认只监测。关闭 U 盘窗口，安全弹出并
   **物理拔掉 SanDisk**。保持手机端和鼠标连接。
2. 仅有一个运行中的 `ACPI\PNP0D10`、一个双端口根集线器、根 P1 的 `05E3:0610`
   及其下一个 `18F8:1286` 鼠标时，连续三次完整采样后会显示绿色行。根 P2 与其他
   下游端口都应为空。点击绿色行并选择“是”。确认框默认选“否”。没有绿色行时
   保持连接并拍摄窗口，检查当前设备和提示。
3. 看到“已确认”后，拔掉整个 Type-C 转接头，等 3 秒再插回，保持连接至少 20 秒。
   期间不要接入 U 盘。拍下返回码、根 P1、外接端口和最近变化，并验证鼠标能否移动。
   USB 可能短暂中断，若无法恢复可能需要手动重启手机。

断开时最多保留 5 秒供旧设备退出。只有两个根端口均成功查询且持续报告未连接
达 10 秒、至少 15 次采样、没有外接集线器，并且立即复查仍匹配相同控制器，才调用
[PnPUtil /restart-device](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/pnputil-command-syntax#restart-device)。
使用内置 `X:\Windows\System32\pnputil.exe` 和确认时的完整实例 ID，不使用通配符、
强制选项或系统重启参数。任何额外设备、倒计时中的查询失败、超过 1.5 秒的采样间断
或确认后累计 45 秒超时都会阻止启动。每个进程最多尝试一次。关闭窗口可取消尚未发起
的请求，已经启动的 PnPUtil 会自行运行完毕。

| 窗口显示 | 如何判断 |
| --- | --- |
| 跳过或未执行 | 本轮没有请求控制器重启 |
| 返回 0 | 命令报告成功，仍需确认根 P1、鼠标配置和移动情况 |
| 返回 3010 | Windows 要求重启才能完成，工具不会自动重启 |
| 其他返回码、启动失败或长时间未退出 | 记录原值及采样时间，工具不会强制处理或重试 |

返回值参考微软 [PnPUtil 返回码](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/pnputil-return-values)。
若命令成功而根 P1 仍未连接，说明本轮 PnP 操作不足以恢复上游连接，无法单独定位到电源或 PHY。

~~~sh
export MINGW_HEADERS="$PWD/out/winpe-performance/tools/usr/share/mingw-w64/include"
dest=out/winpe-performance/usb-check2
bash scripts/build-winpe-usb-ports.sh --recheck "$dest"
(cd "$dest" && sha256sum -c SHA256SUMS)
cc -std=c11 -Wall -Wextra scripts/test-winpe-usb-recheck.c -o "$dest/policy-test"
"$dest/policy-test"
~~~

初版 `e24774e` 的记录如下。当前脚本用同一参数构建 [CHECK2](#check2-根集线器与端口复查)。

2026-12-12，核对常亮版 `boot.wim` 内的 ARM64 PnPUtil 及 6 个 DLL 的 58 项导入。
主机模拟覆盖确认、U 盘未拔、断开过渡、重连、查询异常、控制器变化、最终复查、
超时和单次调用，含命令行及返回码 3010。默认版两文件与原版本逐字节相同。
经用户同意，仅在 SanDisk 的 Ventoy 数据分区新建 `K60-RECHECK` 目录，写入下面两个文件。
卸载后只读重挂，新旧四个文件均通过 SHA-256 校验，再次卸载。未挂载 `VTOYEFI`，
未更改手机或 PE 镜像。构建、校验和模拟日志在 `out/winpe-performance/usb-recheck/`。

| 文件 | SHA-256 |
| --- | --- |
| `K60-RECHECK.exe` | `d4baab5c963efba51a7922edd9dfb6f918338061ce9c3582b70030bc8054af50` |
| `START.cmd` | `bc59c9ac3cb58ca79d8f0d734e92b62f5690b6266b1a0c4ee7252faff9503b1b` |

2026-12-12，用户实测拔掉 SanDisk 后一直没有出现绿色确认行。第 30 秒设备列表
缩短，第 61 秒根 P1 一度显示 `0000:0000`、配置 0，第 64 秒变成未连接。
第 114 秒第 225 次采样，根 P1、P2 都未连接，xHCI 设备节点为 `0180000A`，
最近电源状态为 D0。工具仍在“仅监测”，未执行控制器重启，没有 PnPUtil 返回码。
旧版的“端口查询或根集线器归属检查未通过”合并了多个条件，无法从照片区分原因。
原图只保存在本地 `out/winpe-performance/usb-recheck/hardware/recheck-171330.jpg`。

#### CHECK2 根集线器与端口复查

`30ca668` 保留原有的设备限制、人工确认、双端口持续未连接 10 秒、最终复查和
单次调用。用户拔掉 SanDisk 后，先确认窗口标题含 CHECK2。若 5 秒后没有绿色行，
保留原集线器、鼠标和 Type-C 连接，拍摄含具体提示、“归属”和“已读”的窗口。
只有点击绿色行、选“是”并看见“已确认”后，才拔下整个转接头，等 3 秒插回。
保持连接 20 秒，核对根 P1、鼠标和命令结果。

| 观察项 | 修订版的处理 |
| --- | --- |
| 归属为上级 ID | 向上最多查四级，按完整的设备实例 ID 匹配唯一运行中的 xHCI。遇到另一台 PNP0D10 立即拒绝 |
| 归属为主控名称 | 在目标实例的唯一活动主控接口上查找根集线器名称，去除路径前缀后比对完整名称 |
| 已读端口数 | 统计完整应答，包括未连接的下游端口。任何端口缺失都会阻止操作 |
| 端口号为零复查 | 若响应未保留输入端口号，按相同端口号重新查询。两次状态、设备类型、VID/PID、配置须一致，端口号非零却矛盾时直接拒绝 |

第一版照片没有给出具体拦截条件，不能据此断定设备返回了零端口号或存在中间节点。
微软的[端口查询说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/usbioctl/ni-usbioctl-ioctl_usb_get_node_connection_information_ex)
将 `ConnectionIndex` 指定为输入。复查是该工具增加的验证措施。
实例查询使用 [CM_Get_Device_IDW](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_get_device_idw)
和 [CM_Get_Device_Interface_ListW](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_get_device_interface_listw)。
主控查询参考 [USBView enum.c 第 1533–1584 行](https://github.com/microsoft/Windows-driver-samples/blob/0250f5db3ef51843d27570c83dc59acd1c1b14b8/usb/usbview/enum.c#L1533-L1584)
和 [IOCTL_USB_GET_ROOT_HUB_NAME](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/usbioctl/ni-usbioctl-ioctl_usb_get_root_hub_name)。

2026-12-12，核对常亮版系统 DLL 的 59 项导入。主机模拟验证上级 ID、主控名称、
零端口号复查、错误控制器、短应答、冲突应答、未拔盘和单次执行。经用户同意，只在
SanDisk 的 Ventoy 数据分区新建 `K60-CHECK2`。卸载后只读重挂，核对新旧三个目录
六个文件的 SHA-256，再次卸载。未挂载 `VTOYEFI`，未改手机和 PE 镜像。
本地产物及日志在 `out/winpe-performance/usb-check2/`。

| 文件 | SHA-256 |
| --- | --- |
| `K60-CHECK2.exe` | `8ab4930ec1eb842eb5c18265e2d4d665c1b7f7c0bd937ad0eb5e935289a0f182` |
| `START.cmd` | `869915490eba57c6b3fe35ac6e5ed0c0d6e527829a6ef155904d110a8efc218b` |

#### 恢复原版 PE 复测 OTG

2026-12-12，按用户选择只恢复 `userdata`，正常重启后用原有 `boot_b` 进入 PE。
**鼠标起初能移动，重插整个 Type-C 转接头后失效。** 恢复默认熄屏时间后仍复现，
不能把重插故障归因于常亮设置。此前只换 USB-A 插头能恢复的测试仍可作为临时用法。

- 核对原版和常亮版 WIM 的 11,607 个路径和文件流哈希，仅
  `Program Files\StartAllBack\StartAllBack.reg` 不同。第 394–395、398–399 行是平衡和
  高性能计划的交流、直流 `VIDEOIDLE`，原版 300 秒，常亮版 0 秒。未改睡眠超时、
  USB 选择性挂起或驱动。原版曾发生黑屏后无法唤醒，黑屏本身不能证明已进入休眠。
- 临时启动和随后写入的 `f0aac84` 在本地对应同一个 SHA-256
  `9603ffffb259ee080959a42800057d8c519e772175db75194f3f31de1e2f6b65`。
  当时两次均用常亮版。后来经单独授权换成了 `04eb919`，本次仍用这个时钟版。
  本地记录没有指向刷错镜像。临时启动日志只记载大小和结果，设备不支持 Fastboot
  `fetch`，没有机内分区回读哈希。
- 本地原版 FAT32 镜像通过 `fsck.fat -n`，SHA-256 为
  `99a2cdaf4193c88acd6a71f2cc713e0adaa2989efe744ee42403986db0ce906f`。
  从中取出的 WIM 与 [V4.0.3 发布包](https://github.com/bydjpe-support/BYDJPE/releases/tag/20261112)
  的 `data/boot/BOOT/boot.wim` 一致，SHA-256 为
  `fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636`。
  BCD、`BOOTAA64.EFI` 和 `boot.sdi` 与原引导文件一致。
- Fastboot 提示跳过复制 `userdata` 的 AVB 页脚，两段发送、写入和正常重启均返回
  `OKAY`。未写入启动分区、切槽或重置重试次数。重启前 B 槽剩余 4 次，
  `slot-successful:b=no`，重启后未再查询。日志位于
  `out/winpe-performance/hw-acpi/original-userdata/`，WIM 对比结果位于同级 `check/`。

### 八核内存和 GPU 的 ACPI 表

`a058c85` 是独立的八核测试配置。**只在构建机校验过，未临时启动或写入手机。**
保持现有的 UFS、USB、BootShim、打包用 DTB 和 PE，不开发或注入驱动。

| 高地址窗口 | 高地址物理区间，右端不含 | 预计 PE 可见 | 用途 |
| --- | --- | --- | --- |
| 5 GiB | `[0x900000000, 0xA40000000)` | 约 5.4 GiB | 保持现有内存布局，单独验证新表 |
| 8 GiB | `[0x840000000, 0xA40000000)` | 约 8.4 GiB | 在 16 GB 测试机上向低地址扩展 3 GiB |

两个配置均含 384 MiB 低地址常规内存。实际可用量受固件和系统预留影响。
原始的 5 GiB 来自 `6244582` 提交记录及实际描述符。扩展范围同时落在
[16 GB 板级描述第 70–77 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian.dts#L70)
和 [12 GB 原厂设备树第 23–30 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L23-L30)
的 DDR 区段内。保留 4–32 GiB 地址空洞，保持原有上界，避开此前观察到的
`0xA69B78000` 保留区。缺少本台 16 GB 设备完整的运行时保留区清单，未开放全部内存。
额外的 3 GiB 仍可能导致启动失败或不稳定。

#### 内存与处理器

- [MondrianDdr.h](../Platforms/Xiaomi/mondrianPkg/Include/MondrianDdr.h) 统一设置内存边界。
  [MemoryMapLib.c 第 69–98 行](../Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/MemoryMapLib.c#L69-L98)
  描述固件内存，`Silicon/Silicium/SiliciumPkg/Library/MemoryInitPeiLib/MemoryInitPei.c`
  第 89–146 行据此建立 HOB 和 MMU 映射。加载器通过
  [UEFI GetMemoryMap](https://uefi.org/specs/ACPI/6.6/15_System_Address_Map_Interfaces.html)
  获取系统内存，单独添加 SRAT 不能扩容。
- [SRAT](../Platforms/Xiaomi/mondrian/WinPeSrat.aslc) 把 UID 0–7、ITS 0 和五段内存归入域 0。
  三段启动服务内存避开运行时的 Info Blk 和 Log Buffer，其余两段为低地址常规内存和
  高地址窗口。帧缓冲、内核保留区和其他保留区不作为可分配内存发布。
- [PPTT](../Platforms/Xiaomi/mondrian/WinPePptt.aslc) 描述一个物理封装和八个无 SMT 的核心。
  这样可以验证任务管理器原先显示八个插槽的原因。实际显示尚未验证。
  CPU 编号和三个时钟域参考 [sm8450.dtsi 第 55–246 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L55)，
  封装关系参考 `Silicium-ACPI` 的 `1c8bd63` 中
  `Silicon/Qualcomm/Palima/Decompiled/PPTT.dsl` 第 56–68、136–147 行。
  依照 [ACPI 6.5 第 5.2.16、5.2.30 节](https://uefi.org/sites/default/files/resources/ACPI_Spec_6_5_Aug29.pdf)，
  未测全缓存属性前省略可选的缓存节点。

#### GPU 枚举

[WinPeGpu.asl](../Platforms/Xiaomi/mondrian/WinPeGpu.asl) 单独发布 `\_SB.GPU0`。
`_STR` 为 `Qualcomm Adreno 730 (SM8475)`，类别为 3D 控制器。
`ACPI\K60G0730` 是项目自定的枚举 ID，未确认相应的厂商 Windows ID。
设备管理器可能显示未知设备。该表没有寄存器写操作，不启动 GPU 或接管显示。
没有匹配的图形驱动，不能据此获得 Adreno 硬件加速或保证桌面更流畅。
[微软对 BasicDisplay 和 BasicRender 的说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/microsoft-basic-display-driver)
介绍了 UEFI 帧缓冲与软件渲染的关系。

- [sm8450.dtsi 第 2427–2445 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L2427)
  给出主寄存器、CX 和 CX 调试区，基址及长度依次为 `0x03D00000+0x40000`、
  `0x03D9E000+0x1000` 和 `0x03D61000+0x800`。高电平 SPI 300 对应 GSIV 332。
  未声明显示引擎、GMU 或 SMMU 资源。
- [K60 GPU 覆盖文件第 3–10 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-gpu.dtsi#L3)
  和 [原厂设备树第 17560–17570 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L17560-L17570)
  确认 Adreno 730v3。检查 UniXNU-pong `ffdad78` 的 `board.toml`、`scripts/`、
  `migration/` 和 [userland/README.md 第 23、70 行](https://github.com/AGXMX666/UniXNU-pong/blob/ffdad781cb16b42a1fb5c984f77998253b821d8c/userland/README.md#L23-L70)，
  没有找到适用于 K60 的 WinPE 内存或 GPU ACPI 先行实现。

#### 构建与离线核对

按 [README 的构建步骤](../README.md#构建固件) 设置环境和应用补丁后，在仓库根目录执行。
保留默认的 `MONDRIAN_WINPE_HW=0` 时不会加入上述三张表。启用时要求八核、USB
和固件侧只读 UFS。下列命令只生成和检查本地文件。

```bash
set -euo pipefail
mkdir -p out/hw-check
for high in 5 8; do
  build -a AARCH64 -p mondrianPkg/mondrian.dsc -b DEBUG -t CLANGPDB \
    -D FD_BASE=0xA7400000 -D FD_SIZE=0x300000 -D FD_BLOCKS=0x300 \
    -D DEVICE_MODEL=0 -D ENABLE_SECUREBOOT=0 \
    -D MONDRIAN_WINPE=1 -D MONDRIAN_UEFI_UFS=1 -D MONDRIAN_WINPE_USB=1 \
    -D MONDRIAN_WINPE_CPUS=8 -D MONDRIAN_WINPE_HW=1 -D MONDRIAN_WINPE_HIGH_GIB="$high"
  fd="Build/mondrianWinPeHw${high}GiBPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd"
  base="out/hw-check/k60-winpe-hw-8cpu-${high}g"
  cat BootShim/BootShim.bin "$fd" | gzip -n -9 > "$base.kernel"
  cat Resources/DTBs/mondrian.dtb >> "$base.kernel"
  python3 Resources/Scripts/mkbootimg.py --header_version 4 --kernel "$base.kernel" --output "$base.img"
  python3 scripts/verify-winpe-hw.py "$base.img" --high-gib "$high"
done
```

2026-12-12 的本地镜像位于 `out/winpe-performance/hw-acpi/`。均为 496 KiB Android
boot v4 固件，不含 PE 或 ramdisk。构建时间会影响哈希。

| 文件 | SHA-256 |
| --- | --- |
| `k60-winpe-hw-8cpu-5g.img` | `ee6cff459aa313fc56de3545c6046abe7752514d0b532ed68ad36cdaf57382a7` |
| `k60-winpe-hw-8cpu-8g.img` | `fa78437a4f6c79908dde23e2b0a38c7e3e2f1ed3dab711374741460536bee529` |

- [校验脚本](../scripts/verify-winpe-hw.py) 从成品提取固件和 ACPI，确认 SEC 和
  FVMAIN 内共 16 份内存描述符一致，SRAT 匹配内存、MADT 和 ITS，PPTT 的八个叶节点
  对应 UID 0–7。用 `acpiexec` 求值 CPU 与 GPU 对象，核对名称、硬件 ID、资源和中断。
  C 生成的二进制表在安装时按表头长度计算校验和，见
  `Mu_Basecore/MdeModulePkg/Universal/Acpi/AcpiPlatformDxe/AcpiPlatform.c` 第 189–229 行。
- 另行同时加载 DSDT、USB 和 GPU 两张 SSDT，两个配置都能取到 `PNP0D10` 和
  `K60G0730` 的资源。两版 FVMAIN 中 52 个 EFI 模块的可执行节逐字节一致。
  和现有时钟版对比，原四张静态表保持一致。重新构建导致的 FVMAIN 指令差异
  均为自动生成的断言行号，SEC 另有构建时间和字符串地址的差异。构建沿用时钟版
  已有的 `HwResetSystemLib` 库类别警告。
- 构建拒绝无效开关、缺少开关时的扩容、错误核数和不支持的容量。离线测试还验证
  错误的配置、旧 SRAT、单份映射不一致、错误的父节点、AML 校验和错误和重算校验和
  后的错误 GPU 中断号都被拒绝。构建与校验日志见 `5g/`、`8g/` 和 `check/`。

后续实机验证应分别记录任务管理器的内存总量、物理插槽、核心和逻辑处理器数，
并在设备管理器的硬件 ID 中查找 `ACPI\K60G0730`。即使设备名称未解析，也可用硬件 ID
核对枚举。未测量内存压力下的稳定性和桌面响应速度。

### 16 GB 版动态内存映射

2026-12-12，`feat/k60-winpe-16gb` 的固件版本为 `c793019`。本地文件在
`out/winpe-performance/full-ddr/k60-winpe-hw-8cpu-ddr16.img`，500 KiB。
这是 Android boot v4 格式的八核 UEFI，
不含 PE 或 ramdisk，保留 GPU 枚举和原有的 USB、UFS 逻辑。没有新增设备驱动。

| 指标 | 测试结果 |
| --- | --- |
| 成品 SHA-256 | `e3819f3527287ebc7e236649fa9e8aaea73230dc7d6cd6c859a2a9bf8e9b2c3c` |
| 16 GB 设备树中的内存段合计 | 16,075 MiB，已排除物理空洞 |
| 模拟的普通内存及可回收启动服务内存 | 15,078.902 MiB，约 14.73 GiB，15 个区间 |
| 地址不匹配时的原布局 | 5,518.965 MiB，约 5.39 GiB，5 个区间 |

上述容量按模拟输入计算。PE 实际可分配的页还受实机预留和系统占用影响。未通过
修改 SMBIOS 容量字段或放宽启动参数虚报内存。不能用模拟结果确认手机已经启用。

#### 如何选择内存范围

[板级 DTS 第 70–77 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian.dts#L70)
的六段地址合并相邻的最后两段后，与[另一台 16 GiB K60 的记录第 24–26 行](https://github.com/Emilelu/UniXNU-mondrian/issues/1)
吻合。五段物理区间的末地址都不包含在内。

```text
0x080000000 .. 0x0EA000000
0x0F4600000 .. 0x100000000
0x800000000 .. 0x835300000
0x835900000 .. 0x837700000
0x840000000 .. 0xB80000000
```

1. `Silicon/Silicium/SiliciumPkg/Sec/AArch64/ModuleEntryPoint.S` 第 16–18 行保留 ABL
   传入的 x0。参考 [BootLib 第 519–542 行](https://github.com/arter97/android_bootable_bootloader_edk2/blob/fd752ab1b6d81ffaec0a9e86ed2b74e7eac9f4fe/QcomModulePkg/Library/BootLib/UpdateDeviceTree.c#L519-L542)
   和[第 614–632 行](https://github.com/arter97/android_bootable_bootloader_edk2/blob/fd752ab1b6d81ffaec0a9e86ed2b74e7eac9f4fe/QcomModulePkg/Library/BootLib/UpdateDeviceTree.c#L614-L632)，
   启动加载器可按 RAM 分区重写 `/memory/reg`。该源码仅作参考。本机启动时读到 6 个元组。
   原封不动的打包 DTB 只描述 5 GiB，不能触发扩容。
2. [Banks.c](../Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/Banks.c#L47)
   核对每个元组的边界、对齐、互斥、总覆盖和可选的 `ddr_size`。从新增区域按页扣除
   [设备树](https://devicetree-specification.readthedocs.io/en/latest/chapter3-devicenodes.html)
   的保留表和 `/reserved-memory` 固定地址。低地址只补板级空隙和 WinPE 无需的 XNU
   内核区。保留 ABL 暂存区、帧缓冲、SMEM、调制解调器、RMTFS 和可信执行环境区域。
   参考[原厂保留区第 42–373 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L42-L373)
   及 [K60 内存覆盖文件第 29–67 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-memory.dtsi#L29)。
   没有将其他容量机型日志中 `0xA69B78000` 处的保留区推定为本机固定边界。若 ABL
   和现有资料均遗漏了保留区，实机仍可能异常。没有对候选地址做破坏性探测。
3. [FullMemoryMap.c](../Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/FullMemoryMap.c#L23)
   只在 SEC 中选用新布局。由原有 MemoryPeim 排序并建立 HOB 和 MMU 映射。新配置
   不再运行第二轮按 SMEM 填补空洞的 RamManagerDxe。SEC 构造函数在内存初始化后
   将实际采用的区间写入 GUID HOB，包含回退情形。
4. [DdrTables.c](../Platforms/Xiaomi/mondrianPkg/Library/WinPeDdrAcpiLib/DdrTables.c#L114)
   通过 `Silicon/Silicium/SiliciumPkg/Library/BootManagerLib/BootManager.c` 第 781 行的
   既有接口创建 SRAT。物理布局匹配时，将 SMBIOS Type 19 的连续地址描述替换为五段，
   保留 Type 16 和 Type 17 的容量计算。检查 UniXNU-pong `ffdad78` 的 `board.toml`
   第 39–75 行、`userland/`、`scripts/` 和 `migration/`，没有找到相同的 WinPE 实现。

#### 构建和检查

沿用上一节的八核 `build` 参数，将 `-D MONDRIAN_WINPE_HIGH_GIB="$high"` 换成
`-D MONDRIAN_WINPE_DDR16=1`，保留 `MONDRIAN_WINPE_HW=1`。固件输入文件改为
`Build/mondrianWinPeDdr16Pkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd`。
在仓库根目录完成同样的打包后，使用匹配的构建目录运行以下检查。

```bash
dir=out/winpe-performance/full-ddr
(cd "$dir" && sha256sum -c k60-winpe-hw-8cpu-ddr16.img.sha256)
python3 scripts/test-winpe-ddr16.py "$dir/k60-winpe-hw-8cpu-ddr16.img" --save "$dir/checks"
```

[测试程序](../scripts/test-winpe-ddr16.py) 使用 Unicorn 执行对应镜像的 ARM64 代码，
模拟 HOB 和协议调用，核对内存表、SRAT 长度与校验和以及 SMBIOS Type 19 地址。
19 组输入通过，包括五段、六段、逆序、重叠、错误机型容量、非法指针、地址溢出、
未对齐保留页和保留表容量不足。未模拟整机启动或真实 DRAM 读写。
原有高地址 5 和 8 GiB 配置均重新编译并通过原校验。构建仍有
`HwResetSystemLib` 库类别警告。

在 `UFS diagnostics (read-only)` 返回页查看
[`DDR` 行](../Platforms/Xiaomi/mondrianPkg/Application/MondrianBootActions/MondrianBootActions.c#L476-L498)。
代码 1 表示匹配 16 GB 布局，2 表示设备树无效，3 表示内存段不匹配，
4 表示预留信息或范围限制不支持，5 表示描述符冲突或数量越界。代码 2–5 采用原布局。

#### 16 GB 版写入记录

2026-12-13，经用户授权，将上表中的 500 KiB 镜像写入 `boot_b`，随后正常重启一次。
设备为 `mondrian`，处于 bootloader Fastboot。发送、写入和重启均返回 `OKAY`。
写入前后均为 B 槽，剩余重试次数从 3 恢复为 7，重启前成功标志为 `no`。
未切槽，未写入 `boot_a` 或 `userdata`，保留原版 BYDJ PE V4.0.3。

写入前后已核对本地镜像 SHA-256。此机 Fastboot 不支持 `fetch`，没有对分区回读比对。
检查和操作日志在 `out/winpe-performance/full-ddr/install-boot-b/`。
上版 `04eb919` 镜像和校验值见[参考时钟对照](#eusb2-phy-参考时钟对照)。

首次从 B 槽重启进入 UEFI。用户提供的诊断页照片显示 6 个 UFS LUN 的主备 GPT
均通过 CRC，末行为 `DDR fallback, 5518 MiB mapped, ABL 6, code 4`。
这说明 [6 元组通过物理布局校验](../Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/Banks.c#L47)，
随后预留区检查拒绝扩容。该版本没有报告具体节点，无法据照片确定哪个检查失败。
此处记录的是 UEFI 映射量，未取得本次启动的 PE 内存读数。

#### K60 预留区兼容修订版

2026-12-13，分支 `fix/k60-ddr-reservations`。固件 `e449815`、测试 `b02fa2a`。
在 `out/winpe-performance/ddr16-reservations/` 单独保存
`k60-winpe-hw-8cpu-ddr16-r2.img`，500 KiB，SHA-256 为
`8b98235bfec53918b29f6936568f95e6053af1551318d7b3ce1a7e3504d644df`。
采用上一节的八核配置，保留原有 BootShim、打包 DTB、USB、UFS 和 GPU ACPI。
没有新增驱动，也没有修改 PE。

把 16 GB 的 6 段物理地址分别与两组预留区组合，执行两个版本各自链接的 SEC 代码。
第一组取自[原厂树第 42–373 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L42-L373)。
第二组取自仓库内 [FdtBlob](../Platforms/Xiaomi/mondrianPkg/FdtBlob/Source.txt#L1-L2)
的 `sm8475-xiaomi-mondrian.dtb`，用 `dtc -I dtb -O dts` 反编译后读取第 26–387 行。
两组都是离线组合，未将这些 DTB 替换到启动镜像中。

| 输入的预留区节点 | 原版 `c793019` | 修订版 `e449815` |
| --- | --- | --- |
| 保留完整预留区 | 代码 4，5518 MiB | 代码 1，15078 MiB |
| 单独去掉任一占位节点 | 代码 4，5518 MiB | 代码 1，15078 MiB |
| 去掉两个占位节点 | 代码 1，15078 MiB | 代码 1，15078 MiB |

两个占位节点都没有 `reg` 和 `size`。未找到 UniXNU-pong 的同类 WinPE 处理。
修订版[核对节点名称、属性和长度](../Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/Banks.c#L188-L270)，
只对这两种已知写法采用板级保留范围。

- [trust_ui_vm_region@e0b00000](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L198-L200)
  只有 `no-map`。保留 [SM8450 基础树第 771–774 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L771)
  的整段 `[0xe0b00000, 0xe55f3000)`。
- [ramoops_region](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L348-L367)
  的兼容串、分配范围及 `mem-type` 必须匹配。另有固定的崩溃日志区，
  [K60 内存覆盖文件第 54–60 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-memory.dtsi#L54)
  也将 `[0xa7000000, 0xa7400000)` 保留。

有 `reg` 的节点一律按地址处理。未知占位节点、错误格式或范围越界仍触发回退。
[诊断页](../Platforms/Xiaomi/mondrianPkg/Application/MondrianBootActions/MondrianBootActions.c#L495-L505)
的 `DDR markers` 显示匹配到的两个节点，代码 4 另有 `DDR rejected` 提示。
共 35 组检查通过，包括畸形预留区、地址裁剪、回退诊断和 SRAT 一致性。
完整的两组预留区对照在 `checks/before.txt` 与 `checks/after.txt`，
其余检查在 `checks/results.txt`。模拟容量不代表 PE 已启用的内存。

经用户授权，将修订版只写入 `boot_b` 并正常重启一次。发送、写入和重启均
返回 `OKAY`。写入前后均为 B 槽，重试次数从 5 恢复到 7，重启前成功标志为 `no`。
写入前后本地镜像哈希一致。设备不支持分区回读，未改动原版 PE 和 A 槽。
本次日志在 `out/winpe-performance/ddr16-reservations/install-boot-b/`。

用户提供的修订版实机诊断页显示如下结果。

```text
UFS LUNs: 6. GPT verified: 6.
K60 UFS diagnostics: Success
DDR 16 GiB, 15078 MiB mapped, ABL 6, code 1
DDR markers: trust-ui 1, ramoops 1
```

实机匹配了两处占位节点，启用了 16 GB 布局。UEFI 报告的映射量比首版增加
9560 MiB，约 9.34 GiB。该数字按可用区间求和，包括可回收的启动服务内存。
它不代表 PE 空闲内存，也不验证每一页能稳定读写。

#### 修订版在原版 PE 中的内存读数

2026-12-13，使用 `boot_b` 的 `e449815` 正常启动内置原版 BYDJ PE V4.0.3。
用户提供的任务管理器「性能 → 内存」照片显示以下数值，单位沿用界面。

| 指标 | 实测 |
| --- | --- |
| 识别的物理内存 | 16.0 GB |
| 为硬件保留的内存 | 1.3 GB |
| 系统可使用的总量 | 14.7 GB |
| 拍照时使用中 | 2.1 GB（14%） |
| 拍照时可用 | 12.6 GB |

系统可使用的总量与 UEFI 的 15078 MiB 一致。保留区仍隔离在普通内存之外。
这次验证覆盖固件选择、PE 启动和容量识别。尚未进行全地址读写压力测试。

## Adreno 730v3 的设备枚举与移植

随后用户发来的 `IMG_20261213_091346.jpg` 显示设备管理器列出了八个处理器及一个
“未知设备”。用户打开详细信息后确认硬件 ID 含 `K60G0730`，与
`Platforms/Xiaomi/mondrian/WinPeGpu.asl` 第 8–27 行的项目专用 GPU ID 相符。
原版 BYDJ PE 中未找到匹配的驱动。实机已确认 ACPI 枚举，硬件加速仍未验证。

分支 `feat/k60-a730-winpe-port` 的[移植记录和复现方法](../drivers/k60-a730/README.md)
列出高通 KGSL、Mesa、SharkyWoA 及 K60 板级资料的版本和出处。
本轮在电脑端构建了 Turnip、Zink、Vulkan 加载器、Direct3D 用户态组件和内核静态库。
内核库使用模拟的电源命令数据库和 GMU 应答测试了启动消息。没有实机电源表快照，
尚未在设备上启动 GPU 或完成三套接口的渲染测试。
候选 ACPI 表只参与离线检查。内核驱动还缺硬件启动、受隔离的命令提交和显示输出。
没有安装驱动、重新打包 PE、写入手机分区或更新 U 盘。
本地产物位于 `out/winpe-performance/k60-a730/`，上游源代码、第三方微码和
Windows 组件均未提交到 Git。

## Adreno 730 首次命令提交的电脑端验证

2026-12-13，分支 `feat/k60-a730-first-submit` 继续移植 ARM64 内核代码。
[设计、源码依据及复现步骤](../drivers/k60-a730/FIRST-SUBMIT.md)包括高通 KGSL、
社区 Adreno 740 WDDM 驱动和 SM8475 冷启动资料。开发包位于
`out/winpe-performance/k60-a730/bringup/K60-A730-first-submit-development.zip`。

实验库在电脑上走通了固件检查、GMU 握手、两套页表、认证调用及三次命令提交。
48 组模拟测试包含 2 条成功路径和 46 条异常路径。原版 PE 的内核文件可解析
12 项静态导入。实际认证和写回由模拟器代答，未验证实机 GPU。

两套单独构建的固件各通过 35 组 DDR 检查。只读预检版沿用原表，
资源版只替换静态 GPU SSDT，并在完整内存布局和两个保留区检查通过后，
按需发布 7 条供电记录。6 种模拟采集异常均未发布电源表。两版均未上机。
现有 `boot_b` 和 PE 保持原样。实机仍需板级服务、完整 WDDM 接入和图形输出验证。
