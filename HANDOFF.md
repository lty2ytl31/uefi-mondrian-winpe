# Redmi K60 UEFI 接手说明

本仓库维护 Redmi K60（`mondrian`，SM8475）的 EDK II / Mu-Silicium 固件与 BootShim。
当前工作是完善 ARM64 WinPE 的设备支持。早期八核内存固件源码见
[fix/k60-ddr-reservations](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/fix/k60-ddr-reservations)。
[WinPE 仓库](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/main) ·
[原项目](https://github.com/Emilelu/uefi-mondrian)

## 最新接手状态（2026-12-14 17:20，电脑端离线验证）

- **主分支与关键功能分支**：
  - `feat/k60-touch-display`（最新 `e9c88e8`，位于 `out/k60-screen/source`）：已将 KMDF 驱动链接选项改为 `/tsaware:no` 修复代码 39（`0xC0000018`），并将触控 GPIO 访问门控在有效 OEM8 交接之后修复 QEMU `0x124` 硬件错误。驱动版本：**K60Touch 0.1.0.2**（`oem2.inf`）、**K60A730 0.4.0.1**（`oem0.inf`）、**K60Ufs 0.1.0.0**。
  - `feat/k60-winpe-ufs-boot`（`ae906a5`）：UFS 单卷平铺启动在电脑端验证通过（Windows 仅见 `X: userdata`）。
  - `feat/k60-winpe-persist`（`7600af0`）：BYDJ PE V4.0.3 ARM64 可写 NTFS 平铺版（`out/winpe-performance/bydj-a730-v4/K60-BYDJ-4.0.3-A730-0.4-Flat.vhdx`）通过两次 ARM64 虚拟机冷启动，保留文件/便携软件与 8 组用户及应用设置。
  - `feat/k60-a730-bo`（`61c543c`，当前主工作区所在分支）：Adreno 730 0.4.0.0 动态 BO、独立 SMMU 页表、受限 2D PM4 IB 与内核阻塞等待完成离线验证；公开仓库 `adreno730-windows-arm64` 已同步至 `bae679b`（含 0.4.0.1 `/tsaware:no` 与触控画布修复）。
- **终版 ARM64 虚拟机验收结果（`out/k60-screen/work/release`）**：
  - 使用 `K60Touch 0.1.0.2` + `K60A730 0.4.0.1` + `K60Ufs 0.1.0.0` 从 `ready3.raw` 启动，已干净进入完整 BYDJ WinPE 测试模式桌面（截图已保存至 `out/k60-screen/kit/Verification/Release-Desktop.png`），**无 `0x124` 蓝屏**，桌面可见 `K60-Save`、`K60-Restart`、`K60-Shutdown`、`K60-Screen` 及触控程序自动启动后的琥珀色诊断提示点。
  - 虚拟机已安全关闭；磁盘写入审计通过：**32,575 次写入（293,289,984 字节）全部落在允许的 LUN 0 NTFS 范围 LBA `[3197954, 7392254]`（边界 `[3197952, 7392256)`，越界 0 次）**，`lun1.img`–`lun5.img` 全部 5 份诱饵 LUN 的 SHA-256 校验未发生任何变化。
  - 离线卷检查 `out/k60-screen/log/finished3` 全部 PASS。
- **最终交付包（已全部校验通过并清理临时盘）**：
  - 交付目录：`out/k60-screen/kit/`，已生成 `K60-BYDJ-4.0.3-UFS-Touch-userdata.sparse.img`（2,768,212,920 字节，展开 Raw SHA-256 `224ea31ffebce868f1d0c4ec1b1b0cf849affcdc80a28741b9b80592d3094e2a`）、`K60-mondrian-16G-UFS-Touch-boot_b.img`、`Driver/`、`Adreno/`、`Apps/`、`Verification/`、`RESULTS.md` 与 `SHA256SUMS`；`log/packed3` 与 `sha256sum -c SHA256SUMS` 全部 PASS。
  - 已清理 `out/k60-screen/work/` 临时构建盘与测试副本（保留 `kit/`、`log/`、`reference/`、`source/` 与全部原版备份）。
- **接手后剩余注意项**：
  1. **Git 身份与未提交项**：`uefi-mondrian/AGENTS.md` 第 28 行已改为 `lty2ytl31 <3037486786@qq.com>`（尚未提交），但 `3037486786@qq.com` 在 GitHub 上关联到账号 `lty2ytl` 而非 `lty2ytl31`；如需归属到 `lty2ytl31`，应改用 `352851815+lty2ytl31@users.noreply.github.com` 或 `lty2ytl31` 实际绑定邮箱；
  2. **未完成项 / 实机边界**：全程未启动手机、未刷机；`uefi-mondrian-winpe` PR #3（`Mu_Basecore`）仍保持开放待实机验证；GPU 仍缺 Windows 板级电源/SMMU/PAS13/复位服务与通用 3D/Vulkan WDDM 图形栈，当前窗口显示为 GDI。

## 电脑端进展（2026-12-14）

最新的单卷测试副本包含 [GT9916 触控](drivers/k60-touch/README.md) 0.1.0.2
和 [Adreno 触控画布](drivers/k60-a730/SCREEN.md) 0.4.0.1。两种 KMDF 驱动
都需要清除终端服务器标志。触控仅在有效 OEM8 交接后访问 GPIO。新固件和 PE
尚未上机。不要把下方旧版虚拟机结果当作新触控、硬件加速或手机读写的证据。

[UFS 平铺启动](docs/K60-UFS-BOOT.md) 在电脑端完成。专用固件与 `K60Ufs` 0.1.0.0
配套，Windows 仅见 `X: userdata`。自动测试连续两次冷启动保留 8 MiB 文件和
HKCU 值。交付版另行从原桌面保存文件、设置并重启，均可读回。五轮共 45,897 次
写入均在允许范围。没有启动手机。实验镜像不适配旧的 FAT32 RAM 启动布局。

[Adreno 730 0.4.0.0](drivers/k60-a730/BO-IB.md) 已在电脑端完成动态 BO、
独立页表、受限二维 PM4 IB 和等待回归。已在独立 BYDJ PE 副本中用原生 DISM
预置为 `oem0.inf`。新建了 RAM 和 [可写 NTFS 平铺版本](docs/K60-PE-FLAT.md)。
用户文件与部分应用设置通过 ARM64 虚拟机重启测试。原版保留。
实机 UFS 写入尚未验证，完整 GPU 板级服务与通用 Vulkan 提交仍待完成。

### 0.3.0.0 历史结果

`feat/k60-a730-render` 已完成 [Adreno 730 首帧和 Vulkan 后端的离线验证](drivers/k60-a730/RENDER.md)。
0.3.0.0 安装器在 `out/winpe-performance/k60-a730/render/`，同目录 `artifacts/`
有对应的 Vulkan 测试程序和 Turnip DLL。ARM64 内核库、PnP、签名 SYS 和安装器
分别通过 50、14、74 和 30 组模拟。Turnip 与内核库已通过二值同步联测。
Linux Turnip 编译目标芯片的着色器并录制命令，lavapipe 生成 CPU 对照图。
手机仍为 `e449815`。缺少完整资源、OEM7 和 Windows 板级服务。
当前没有可用的 WDDM 显示微型端口或实机渲染结果。未启动手机，未改 PE 或 U 盘。

`feat/k60-d7vk` 已加入 [D7VK 2.5](drivers/k60-a730/D7VK.md)。
公开驱动源码在 [adreno730-windows-arm64](https://github.com/lty2ytl31/adreno730-windows-arm64)。
新版图形工具与独立压缩包在 `out/winpe-performance/k60-a730/d7vk/`，
保留原图形工具和 0.2.0.0 内核安装器。x86、ARM64 分别完成 346 项导入核对和
58 次 D3D6、7 状态调用模拟。仍缺可用于渲染的 Vulkan ICD 和完整 GPU 后端。
此次未启动手机，未写入 PE、U 盘或任何手机分区。

## 实机状态（2026-12-13）

- [GPU 独立公开仓库](https://github.com/lty2ytl31/adreno730-windows-arm64)
  的驱动源码采用 GPL-2.0-only。电脑端分支 `feat/k60-a730-power-init`
  已把[供电和首次写回](drivers/k60-a730/POWER.md)接入 KMDF。
  [新版 ARM64 安装器](drivers/k60-a730/PE-SETUP.md)位于
  `out/winpe-performance/k60-a730/power-init/K60-Adreno730-PE-Setup-ARM64.exe`。
  上一级的同名安装器为旧版。新版通过 50 组内核库、14 组 PnP、56 组签名 SYS
  和 25 组安装器模拟。实机固件资源不全，仍缺可信板级提供者，
  原版 PE 可能拒绝本地测试签名。未在手机安装或通电测试。
  原版 PE 从 WIM 加载，
  现用固件没有 Windows UFS 设备表，无法持久保留全部软件、文件和设置。
  未改启动配置、证书库、手机、PE、U 盘或分区。
- 用户在设备管理器确认“未知设备”的硬件 ID 含 `K60G0730`，对应
  `\_SB.GPU0` 的 Adreno 730v3。照片中有八个处理器条目。
  [用户态图形组件](drivers/k60-a730/README.md)的首版在 `feat/k60-a730-winpe-port`。
  后续分支 `feat/k60-a730-first-submit` 增加了[首次提交的内核库和实验固件](drivers/k60-a730/FIRST-SUBMIT.md)。
  `feat/k60-a730-portable` 将检测、校验和组件导出封装为[单个 ARM64 EXE](drivers/k60-a730/README.md#单文件图形工具)，
  位置为 `out/winpe-performance/k60-a730/K60-Adreno730-ARM64.exe`，仅在电脑端测试。
  实机尚缺板级电源、SMMU、PAS13 与复位服务。
  没有可安装的 WDDM 驱动或实机图形加速结果。用户指定仅做电脑端移植，
  本轮没有启动手机或改动已刷入的固件、PE 和 U 盘。
- 当前 `boot_b` 为八核 [16 GB 预留区兼容修订版](docs/K60-WINPE.md#k60-预留区兼容修订版)
  `e449815`。发送、写入和一次正常重启均返回 `OKAY`。写入前后均为 B 槽，
  重试次数从 5 恢复到 7，成功标志仍为 `no`。7 是重启前的值，后续只读查询为 6。
  实机显示 `DDR 16 GiB, 15078 MiB mapped, ABL 6, code 1` 和
  `DDR markers: trust-ui 1, ramoops 1`，6 个 UFS LUN 的 GPT 校验均通过。
  [原版 PE 已进入桌面](docs/K60-WINPE.md#修订版在原版-pe-中的内存读数)。
  任务管理器识别 16.0 GB，硬件保留 1.3 GB，系统可使用 14.7 GB。
  拍照时使用中 2.1 GB，可用 12.6 GB。尚未做大容量读写压力测试。
- 此前将 `c793019` 八核 [16 GB 版固件](docs/K60-WINPE.md#16-gb-版写入记录)写入
  `boot_b`，随后正常重启一次。Fastboot 发送、写入和重启均返回 `OKAY`。写入前后
  均为 B 槽，剩余重试次数从 3 恢复到 7，成功标志仍为 `no`。7 是重启前的值。
- `c793019` 首次启动的 UFS 诊断通过，6 个 LUN 的 GPT 校验均成功。屏幕显示
  `DDR fallback, 5518 MiB mapped, ABL 6, code 4`。6 段 DDR 通过了物理布局检查，
  预留区解析失败，固件实际只映射约 5.39 GiB。
- `userdata` 保留 12 月 12 日恢复的 **BYDJ PE V4.0.3 原版**。PE 基于 Windows 11
  26H1 ARM64（28000.1450），启动卷为 960 MiB FAT32，逻辑扇区 4096 字节。
  当时使用 `04eb919` 时钟版进入桌面，鼠标起初能动，拔插整个 Type-C 转接头后失效。
  原版空闲 5 分钟熄屏，先前黑屏后曾无法唤醒。[原版对照](docs/K60-WINPE.md#恢复原版-pe-复测-otg)
- 实机物理内存为 16 GB。分支 `feat/k60-winpe-hardware-acpi` 的 `a058c85` 增加
  [内存和 GPU 的 ACPI 表](docs/K60-WINPE.md#八核内存和-gpu-的-acpi-表)，另有校验脚本。
  高地址 5 和 8 GiB 两个版本只做过离线验证，未上机，未新增驱动。
- `feat/k60-winpe-16gb` 的 [16 GB 动态映射](docs/K60-WINPE.md#16-gb-版动态内存映射)
  已在 ARM64 模拟环境下验证。设备树与 16 GB 布局匹配时模拟约 14.73 GiB，
  否则回退到原有范围，约 5.39 GiB。模拟容量不代表 PE 实测值。
- UEFI 已实测只读枚举 UFS LUN 0–5，并通过六个 LUN 的主备 GPT CRC 校验。
  PE 启动时从 LUN 0 的 `userdata` 加载 `\EFI\BOOT\BOOTAA64.EFI`，再由 Windows Boot Manager
  将 WIM 加载到内存。固件默认配置只枚举 CPU0，`fadee65` 新增可选八核配置。
- `fadee65` 临时启动已实测进入未精简的 BYDJ PE，任务管理器显示 8 核和
  8 个逻辑处理器。用户确认 PE 桌面 OTG 可热插拔，但 UEFI 仍需手动扫描。
  “插槽 8”的显示与实际封装不符，尚未验证调度和缓存拓扑。
- `f26fbfd` 实测带盘重启可自动识别，保留转接头只换 USB-A 设备可恢复，
  整个转接头拔插后手动扫描仍失败。`d778215` 实测在原生菜单后插读卡器和
  拔插整个 Type-C 转接头均能自动出现 `USB boot`。
  跳过手动扫描直接进内置 PE，鼠标初始可移动，只拔插鼠标 USB-A 能恢复。
  拔插整个转接头后鼠标灯不亮、指针失效，桌面时钟继续走。空闲观察时屏幕保持亮着。
  [自动识别与重插记录](docs/K60-WINPE.md#type-c-重插与常亮版实测)
- `f0aac84` 先通过 `fastboot boot` 临时加载。进入常亮版 PE 后，用户连续两次
  拔插整个 Type-C 转接头，鼠标均恢复移动。随后经用户授权将同一镜像写入 `boot_b`。
  重启前 B 槽剩余重试次数为 7，`slot-successful:b` 仍为 `no`。
  写入后实测 UEFI 读卡器后插和整头重插均自动出现启动项。但 PE 桌面鼠标整头重插
  再次失败。另一次重启后直接接鼠标、跳过读卡器和手动扫描，首次重插仍失败。
  [PE 通知交接实验](docs/K60-WINPE.md#内置-pe-的-type-c-通知交接实验)
- `04eb919` 单独开启 eUSB2 PHY 的 GCC 参考时钟，并显示首次采样和当前时钟状态。
  PE 中首次重插整个转接头后鼠标灯不亮，再拔插 USB-A 未恢复，桌面时钟仍在走。
  换接带灯转接头后转接头灯亮，鼠标无反应。未记录到时钟寄存器读数。
  [参考时钟对照与写入记录](docs/K60-WINPE.md#eusb2-phy-参考时钟对照)
- `07fc42b` 为独立的 [PE 桌面 USB 端口监测工具](docs/K60-WINPE.md#pe-桌面-usb-端口监测)。
  已将程序和启动脚本放入 SanDisk Ventoy 数据分区的 `K60-USB` 目录并读回校验。
  本地副本在 `out/winpe-performance/usb-ports/K60-USB/`。此次未改手机镜像。
  两张实机照片显示，原先连接 `05E3:0610` 的根 P1 从第 96 秒到第 119 秒均未报告
  重新连接。采样数从 167 增至 234，xHCI 设备节点仍显示运行中。根 P2 始终未连接。
- `e24774e` 为[一次性 USB 控制器重启测试](docs/K60-WINPE.md#pe-单次重启-usb-控制器测试)。
  已在同一只 SanDisk 的 `K60-RECHECK` 目录放入程序和启动脚本，读回校验通过。
  先拔掉 U 盘，保留原集线器和鼠标，在窗口确认后才允许测试。未写入手机。
  实机拔掉 SanDisk 后始终没有绿色行，停留在“仅监测”，未调用 PnPUtil。
  第 64 秒根 P1 变为未连接，至第 114 秒仍未恢复。Windows 报告最近电源状态 D0。
- `30ca668` 修订了[根集线器与端口核对](docs/K60-WINPE.md#check2-根集线器与端口复查)。
  已将 `K60-CHECK2` 放到同一只 SanDisk，三个目录六个文件读回校验通过。
  若未出现绿色行，保留原集线器和鼠标，拍下 CHECK2 窗口的具体提示和归属行。
- OTG 固件沿用 ABL 的电源和时钟配置，重新初始化 eUSB2 PHY 后将 DWC3 切换为主机，
  并在 USB DMA 就绪后发布 `PNP0D10` SSDT。
- 实机已验证放大后的原生 Boot Manager、音量加减、电源确认、诊断返回、重启和进入
  bootloader fastboot。此前实测的单核固件是 `c8ee957` 的 eUSB2 PHY 测试版。
- `35266b5` 已实测经 PAS 1 从 `modem_b` 启动原厂 ADSP。SMP2P RX/TX 为 `340/340`
  字节，`slave-kernel=00000006`，GLINK 描述符/TX/RX 为 `32/16384/16384` 字节。
  PMIC GLINK 已通过 UCSI 1.0 读取 Type-C 连接器状态。
- 同一 Ventoy 读卡器在电脑上有可读的 `VTOYEFI` 和 ARM64 入口。`35266b5` 保持读卡器
  连接重启后报告 `source, partner 2`，USB 2.0 高速端口 1 已连接并启用
  （`PORTSC=00000E03`），磁盘数为 0。拔插转接头后曾报告 `sink, partner 0`。
- `40962b4` 的日志确认读卡器和另一只 SanDisk U 盘均在 xHCI `SET_ADDRESS` 阶段失败，
  命令完成码为 4（USB Transaction Error）。两次均使用同一个 OTG 转接头。
- `3d7ba31` 实机保持读卡器连接重启后，端口 1 依旧报告 `PORTSC=00000E03`，USB 接口数
  为 0，驱动日志仍是完成码 4。内置 BYDJ PE 已复测进入桌面，鼠标灯未亮且指针未移动。
- `c8ee957` 保持读卡器连接重启后已识别 `05E3:0764`，两个 LUN 中有一个带介质。
  用户从 `USB boot` 进入 ARM64 Ventoy 菜单。换接鼠标后，用户确认内置 BYDJ PE V4.0.3
  进入桌面，鼠标能移动。
  eUSB2 PHY 初始化成功，PTN3222 复位检查报告 `Not Ready`。
  [USB 复测记录与来源](docs/K60-WINPE.md#u-盘启动)
- 早期八核临时启动首次出现 `Not Found`，当时 B 槽重试计数为 0，启动成功标志为
  `no`。经授权执行 `fastboot set_active b` 后计数恢复为 7，同一镜像临时启动返回
  `Booting OKAY`。该次临时启动未刷写镜像。后续进入 fastboot 时需重新核对槽位与剩余次数。
  该设备的 fastboot 不支持 `fetch`，原 `boot_b` 未能备份。
  [Android A/B 启动机制](https://source.android.com/docs/core/architecture/bootloader/updating)

## 下一轮验证

- 16 GB 版已通过 UEFI 诊断和 PE 容量核对。后续设备管理器照片显示八个处理器，
  任务管理器的插槽拓扑仍待核实。`ACPI\K60G0730` 仅用于 GPU 枚举。
- OTG 排查暂缓。若继续，记录 `K60-CHECK2` 的 PnPUtil 返回码、根 P1 和鼠标是否恢复。
  调整 UCSI 通知和参考时钟均未稳定恢复整头重插。此前 `d778215` 在转接头始终
  接在手机上时可单独拔插鼠标，整个转接头拔下之后再拔插鼠标则未必能恢复。
- 八核 PE 空闲后曾黑屏，按电源键无法唤醒，OTG 无响应。原版设置 5 分钟熄屏，
  实际发生时间未知。将熄屏时间设为 60 秒后，用户报告桌面加载完成约 1 分钟后黑屏。
  常亮版曾通过短时空闲观察，目前已恢复原版。不能据黑屏推断系统已经休眠。
  `out/winpe-performance/display-60s/` 和 `display-on/` 的完整 ISO 已通过离线检查。
  [测试方法](docs/K60-WINPE.md#黑屏后无法唤醒的对照测试)
- 已能从 SanDisk U 盘在 PE 桌面运行监测工具。键盘输入和 Windows 11 所需驱动仍待验证。

## 构建与本地镜像

- 当前固件为 `out/winpe-performance/ddr16-reservations/k60-winpe-hw-8cpu-ddr16-r2.img`，
  校验值与镜像同目录，离线检查和两次对照在 `checks/`，写入和重启日志在 `install-boot-b/`。
- 第一版为 `out/winpe-performance/full-ddr/k60-winpe-hw-8cpu-ddr16.img`。
  SHA-256 文件与镜像同目录，模拟结果在 `checks/results.txt`，写入和重启日志在
  `install-boot-b/`。
- 时钟版固件位于 `out/winpe-performance/usb-refclk/k60-winpe-8cpu.img`，固件写入日志在
  同目录的 `install-boot-b/`。当前 PE 镜像为 `out/bydj-pe-v4.0.3/bydj-pe-v4.0.3-userdata.fat`。
  原版 PE 恢复和重启日志在 `out/winpe-performance/hw-acpi/original-userdata/`。
  常亮版保存在 `out/winpe-performance/display-on/k60-bydj-pe-v4.0.3-display-on-userdata.fat`。
- 待测的 `k60-winpe-hw-8cpu-5g.img`、`k60-winpe-hw-8cpu-8g.img` 和校验记录在
  `out/winpe-performance/hw-acpi/`。文件名的 5 和 8 仅指高地址内存窗口。
- `f0aac84` 的镜像和日志位于 `out/winpe-performance/usb-handoff/`。
  [交接版写入记录](docs/K60-WINPE.md#交接版固件写入记录) ·
  [常亮版 PE 写入记录](docs/K60-WINPE.md#type-c-重插与常亮版实测)
- `d778215` 固件保存在 `out/winpe-performance/usb-attach/k60-winpe-8cpu.img`。
  当时的常亮版 PE 和固件写入日志位于 `out/winpe-performance/usb-attach/install-display-on/`。
- 首次八核临时启动使用 `out/winpe-performance/k60-winpe-8cpu.img`，配置为
  `MONDRIAN_WINPE_CPUS=8`，保留完整 BYDJ PE。校验和文件与镜像同目录，
  启动日志和 ACPI 回读结果见 `out/winpe-performance/8cpu/`。
  [八核测试记录](docs/K60-WINPE.md#完整-bydj-pe-v403-的八核测试)
- V4.0.3 固件使用 `MONDRIAN_WINPE=1 MONDRIAN_UEFI_UFS=1 MONDRIAN_WINPE_USB=1`。
  [构建命令、UFS 只读验证与 OTG 配置](docs/K60-WINPE.md)
- UFS 驱动负责固件侧只读访问，OTG DXE 驱动负责 USB 主机交接，板级参数来自 `linux-mondrian`。
  [UFS 驱动](Platforms/Xiaomi/mondrianPkg/Drivers/MondrianUfsDxe) ·
  [OTG DXE 驱动](Platforms/Xiaomi/mondrianPkg/Drivers/MondrianWinPeUsbDxe) ·
  [K60 USB 设备树](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-usb.dtsi#L114)
- 此前实测的单核镜像为 `out/native-boot-manager/k60-winpe-native-boot-manager-eusb2.img`。
  同目录有 SHA-256 校验文件、构建日志和 `fastboot-flash-eusb2-boot_b.log`，还有
  `k60-usb-eusb2-scan-success.jpg` 的实机扫描照片。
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
