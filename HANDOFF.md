# Redmi K60 UEFI 接手说明

本仓库维护 Redmi K60（`mondrian`，SM8475）的 EDK II / Mu-Silicium 固件与 BootShim。
当前工作是完善 ARM64 WinPE 的设备支持，之后再进行 Windows 11 安装。WinPE 源码基于
已归档的原项目，发布在公开仓库的 `main`。
[WinPE 仓库](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/main) ·
[原项目](https://github.com/Emilelu/uefi-mondrian)

## 实机状态（2026-12-12）

- K60 从 `boot_b` 上的 OTG 固件正常重启，已进入 **BYDJ PE V4.0.3** 桌面。该版基于
  Windows 11 26H1 ARM64（28000.1450），启动卷位于 `userdata`，是逻辑扇区为 4096 字节的
  960 MiB FAT32 卷。
- UEFI 已实测只读枚举 UFS LUN 0–5，并通过六个 LUN 的主备 GPT CRC 校验。
  PE 启动时从 LUN 0 的 `userdata` 加载 `\EFI\BOOT\BOOTAA64.EFI`，再由 Windows Boot Manager
  将 WIM 加载到内存。WinPE 的 ACPI 配置当前只枚举 CPU0。
- OTG 固件与对照版均已构建。固件复用 ABL 初始化的 eUSB2 PHY 和 PTN3222 中继器，
  在 DWC3 切换为主机、xHCI 停止且 USB DMA 就绪后发布 `PNP0D10` SSDT。
  VBUS 供电、PE 中的驱动绑定、键盘、鼠标和 U 盘均待实测。
- 实机已验证放大后的原生 Boot Manager、音量加减、电源确认、诊断返回、重启和进入
  bootloader fastboot。`boot_b` 装有 `bf491fa`。USB 扫描结果和 ADSP 详情均已实测放大，
  电源键可返回菜单。详情确认 SMEM 可读、SMP2P RX/TX 均为空、GLINK 描述符/TX/RX
  为 32/16384/0 字节，`modem_a` 和 `modem_b` 均有文件系统句柄。
- 同一 Ventoy 读卡器在电脑上有可读的 `VTOYEFI` 和 ARM64 入口。K60 上两个 xHCI 根端口
  均为 `PORTSC=000002A0`，USB 存储枚举为 0。接鼠标灯不亮，保持读卡器接入重启仍报告
  `No Media`。Type-C、USBIN 和 DCDC 的三个 PMIC PPID 在实机主 SPMI 仲裁表中均未找到。
- K60 原厂设备树和 `linux-mondrian` 都走 ADSP 的 PMIC GLINK/UCSI。原厂 `modem.img` 中的
  `\image\adsp.mdt` 和分段文件已核对，加载跨度与设备预留的 49 MiB 一致。
  [USB 复测记录与来源](docs/K60-WINPE.md#u-盘启动)
- 最近一次按授权直刷 `boot_b` 后，B 槽报告 `slot-retry-count: 7`。后续进入 fastboot 时应
  重新核对槽位，重试计数耗尽时 ABL 可能切槽。该设备的 fastboot 不支持 `fetch`，
  原 `boot_b` 未能备份。
  [Android A/B 启动机制](https://source.android.com/docs/core/architecture/bootloader/updating)

## 下一轮验证

1. `104f82a` 的 ADSP 启动镜像已构建和校验，等待手机进入 bootloader fastboot。
   从 `Rescan USB storage` 的结果页确认首行 ADSP 阶段及两个 `PORTSC`。
   若报告 `DSP ready` 后 U 盘仍无供电，核对 GLINK 接收队列和充电服务的 UCSI 响应。
2. 依次验证外设获得 VBUS、xHCI 建立连接、菜单出现 `USB boot`、从该菜单进入 Ventoy，
   以及内置 V4.0.3 桌面可用。
3. WinPE 中分别验证键盘输入、鼠标移动与点击、打开 U 盘中的现有文件，再继续补齐
   Windows 11 安装所需的驱动。

## 构建与本地镜像

- V4.0.3 固件使用 `MONDRIAN_WINPE=1 MONDRIAN_UEFI_UFS=1 MONDRIAN_WINPE_USB=1`。
  [构建命令、UFS 只读验证与 OTG 配置](docs/K60-WINPE.md)
- UFS 驱动负责固件侧只读访问，OTG DXE 驱动负责 USB 主机交接，板级参数来自 `linux-mondrian`。
  [UFS 驱动](Platforms/Xiaomi/mondrianPkg/Drivers/MondrianUfsDxe) ·
  [OTG DXE 驱动](Platforms/Xiaomi/mondrianPkg/Drivers/MondrianWinPeUsbDxe) ·
  [K60 USB 设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L114)
- 实机已验收的详情镜像为 `out/native-boot-manager/k60-winpe-native-boot-manager-adsp-details.img`。
  ADSP 启动测试镜像为 `out/native-boot-manager/k60-winpe-native-boot-manager-adsp-start.img`，
  源码见 [K60 原生启动菜单功能分支](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/feat/k60-native-boot-manager)。
  V4.0.3 的 FAT32 镜像和写入日志在 `out/bydj-pe-v4.0.3/`，旧版 PE 镜像在 `out/bydj-pe/`。
  PE 安装包可从项目官方渠道获取。[BYDJ PE 官方发布页](https://github.com/bydjpe-support/BYDJPE/releases/tag/20261112)

## UniXNU 27 上游记录（2026-11-25）

原移植固件负责 DarwinBoot 的 fileset 解析、UniXNU 菜单、payload 装载和 BootShim。
K60 的 27 stage-0 已能构建、打包并显示内核文本，根存储与 `unixnu` 分区镜像已就位。
剩余工作是 prelink 未映射槽（AMFI/apfs/sandbox）、显示 framebuffer provider 与 GPU Metal 帧路径。

UniXNU 的移植规划与上机流程保存在设备仓库。
[设备仓库](https://github.com/Emilelu/UniXNU-mondrian) ·
[移植总方案](https://github.com/Emilelu/UniXNU-mondrian/blob/main/docs/engineering/PORTING-PLAN.md) ·
[构建及上机工作流](https://github.com/Emilelu/UniXNU-mondrian/blob/main/docs/engineering/WORKFLOW.md)。
