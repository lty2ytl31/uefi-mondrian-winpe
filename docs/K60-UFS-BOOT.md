# K60 的 Windows ARM64 UFS 启动实验

2026-12-14。适用范围为 Redmi K60 `mondrian` 的 16 GB RAM 和本次记录的 512 GB 存储布局。
在电脑上的 ARM64 虚拟机中已通过 UFS 启动、读写和冷启动验证。**没有在手机上启动这套镜像。**
手机现用固件 `e449815` 和原版 BYDJ PE 保持不变。

两份镜像需要配套使用。Android boot v4 文件面向 `boot_b`，Android sparse 文件面向
`userdata`。写入后者会破坏原有 PE 和该分区上的数据。镜像内的私有 GPT 用来描述两个
受限的存储视图，不能把镜像当作整盘 GPT 或单独的 ESP。旧的 RAM 镜像和原平铺 VHDX
都没有本方案需要的配套布局。不要向其他机型、容量或分区写入。

## Windows 能访问什么

| 对象 | LUN 0 的物理块范围，含起点不含终点 | 访问方式 |
| --- | --- | --- |
| 外层 Android `userdata` | [3115520, 124212217) | 保留原 GPT，校验布局后使用起始部分 |
| 启动盘 `K60BOOT` | [3115520, 3197440) | 固件只读，Windows 磁盘栈不可见 |
| 隔离区与布局标记 | [3197440, 3197696) | 仅在检查布局时读取标记 |
| Windows 磁盘 | [3197696, 7392512) | 一块 4Kn 磁盘，含只读的 GPT 和保护区 |
| NTFS `userdata` | [3197952, 7392256) | 唯一可读写的分区，16 GiB |

每块 4096 字节，Windows 内分区偏移为 1 MiB。首版为该卷分配了 16 GiB。
展开长度为 17,518,559,232 字节，其余空间未映射给 Windows。镜像的初始内容不会保留
旧数据。普通 NTFS 写入仍可破坏卷内文件，驱动的地址检查也不能防止另一个内核级程序直接访问控制器。

- 固件的 [UfsBlockIo.c](../Platforms/Xiaomi/mondrianPkg/Drivers/MondrianUfsDxe/UfsBlockIo.c)
  第 263–297、421–435 行只发布 LUN 0 的两个只读视图。Boot Manager 先从私有 ESP 载入
  `\EFI\BOOT\BOOTAA64.EFI`，再用 BCD 的磁盘和分区 GUID 选中 NTFS。
  [UfsHost.c](../Platforms/Xiaomi/mondrianPkg/Drivers/MondrianUfsDxe/UfsHost.c)
  第 333–360 行在退出引导服务时关闭中断和两条列表，确认空闲后清除 DMA 基址。
  保留已启动的 HCE、链路和 SID `0xe0` 的映射。
- [UserdataUfs.asl](../Platforms/Xiaomi/mondrian/UserdataUfs.asl) 第 5–20 行只声明
  `ACPI\K60U0001`，不声明通用存储兼容 ID。仅新副本中 `K60Ufs` 为启动服务，
  通用 `storufs` 的 Start 设为 4，原文件保留。驱动用本地证书测试签名，未获微软生产签名。
- [共享检查](../Silicon/Silicium/SiliciumPkg/Include/Library/K60UfsLayout.h) 第 89–215 行
  校验容量、外层 GPT 的 37 项、主备表与 CRC、固定标记、两份内层布局和卷引导扇区。
  在发布磁盘之前，固件和驱动分别执行 16 次固定范围的检查读取。Windows 上层读请求只映射
  到内部单分区磁盘，外部的 LUN 1–5、Android 分区和私有 ESP 均不能通过该接口读取。
- [miniport.c](../drivers/k60-ufs/miniport.c) 第 67–149、179–329 行使用 Storport
  半双工队列，接受 8 个带标签请求。由 [transport.h](../drivers/k60-ufs/transport.h)
  第 92–296 行串行提交，使用槽 0 和 128 KiB 数据缓冲。支持 READ / WRITE 10、12、16，
  FUA 和缓存同步。SRB 的地址、目标 LUN 和原始 CDB 均不会原样交给 UFS。
  拒绝设备直通、UNMAP、越界写与跨保护区写。队列超时后不会自动重发结果不明的写入。

## 电脑端复核结果

- Windows 11 ARM64 PE 28000.1450 中通过 DISM 安装为 `oem1.inf`，显示
  `Boot Critical = Yes`。安装目录中的 INF、SYS、CAT 与签名包相同。引导服务、
  ACPI 与 PCI 匹配项、测试签名、两个证书库和 13 个 Storport 导入均通过离线校验。
  Adreno 730 0.4.0.0 保留为 `oem0.inf`。本次未验证 GPU 硬件加速。
- QEMU 11.1.3、AAVMF、Cortex-A76、GICv3、4 核、3072 MiB RAM，挂载 6 个虚拟
  UFS 逻辑盘。主盘按记录生成 37 项外层 GPT，另 5 个盘放入可校验的测试内容。
  AAVMF 在内存中启动 [测试用 EFI 桥接程序](../drivers/k60-ufs/tests/loader.c)，
  启动管理器、BCD 和 Windows 均从虚拟 UFS 读取，未挂载额外的 Windows 引导盘。
  QEMU 使用 PCI UFSHCI 4.1，实机路径是 ACPI UFSHCI 3.0。实际高通控制器的供电、
  IOMMU、中断和固件交接仍需实机验证。
- 从交付版副本进入完整 BYDJ 桌面。在 DiskPart 中只看到磁盘 0、一个主分区、
  一个 `X: userdata` 启动卷。另在桌面写入 `K60Persist\Files\retain.txt` 和
  `HKCU\Software\K60Disk\test`，用 `K60Persist\Shutdown.cmd` 保存关机。
  新进程冷启动后读到 `k60ufs` 和 `passed`。两次桌面启动共 40,947 次写入，
  全部位于允许的 NTFS 范围内。
- 专用的自动测试副本仅更换引导后的测试入口并添加检查工具。
  首次启动创建 8 MiB 文件、刷新、关闭并重开，同时写入 HKCU 测试值。随后关机两次，
  每次都重新启动虚拟机进程并重建固件变量，磁盘层继承上次写入。
  两次都逐字节读回文件，恢复设置值 `0x31465355`，恢复 8 组，错误 0。
- 这三次启动共 4,950 次写入，全部在上表 NTFS 范围内。共 1,392 次缓存同步。
  每次核对 SCSI 命令、底层块操作、写时复制层的改动范围以及 LUN 1–5 的完整 SHA-256。
  三次文件哈希均为 `195e878bc394b5a65da745e685c423920a5129e87db63f42aa98125261a78d88`。
- 布局测试覆盖 53 组条件、20,504 次换算。Unicorn 使用签名后的 ARM64 SYS，
  覆盖两种硬件入口、17 组接管失败、7 组完成异常、4 组并发状态变化、取消与卡死。
  旧版普通 DDR16 配置仍能构建，冲突的 UFS 与 GPU 参数均被拒绝。
- 将 sparse 文件按 768 MiB 限制在电脑端重新分成 4 段。单个镜像中无跳过块，
  分段后模拟写入的范围无重叠、无遗漏，完整展开哈希与 UFS 启动副本的对应区域一致。
  这项检查不涉及手机引导程序实际接受或写入镜像的行为。

在 `X:\K60Persist\Files` 存放文件，在 `X:\K60Persist\Apps` 存放便携软件。请用
`K60Persist\Shutdown.cmd` 或 `Restart.cmd` 完成最终保存。后台也会定期保存选定设置。
WinPE 仍使用 MiniNT。系统服务、运行中加装的驱动、受保护设置、账户和所有注册表删除
操作均无法保证保留。异常断电可能丢失最近的更改。范围见[平铺版说明](K60-PE-FLAT.md)。

## 代码与复测入口

在 [README](../README.md) 中的固件构建环境使用以下配置。默认配置不启用该路径。

```text
-D MONDRIAN_WINPE=1 -D MONDRIAN_UEFI_UFS=1 -D MONDRIAN_WINPE_USB=1
-D MONDRIAN_WINPE_CPUS=8 -D MONDRIAN_WINPE_HW=1 -D MONDRIAN_WINPE_DDR16=1
-D MONDRIAN_UFS_FLAT=1
```

固件输出目录是 `Build/mondrianUserdataPkg/DEBUG_CLANGPDB`。
用 `scripts/test-winpe-ddr16.py IMAGE --ufs-flat` 检查打包后的固件。
以下路径相对 [drivers/k60-ufs](../drivers/k60-ufs)。全部测试只使用普通文件。

1. 用 `bash build.sh TOOLS KEYS OUT` 调用 LLVM 19 和 10.0.28000.0 版 WDK、SDK，
   生成 ARM64 驱动包。签名身份和密钥只在本地。使用其他证书重建时需一并更新副本的信任库。
2. 从独立的平铺 VHDX 副本导出系统，在新的 4Kn、16 GiB NTFS 上展开，卷标为
   `userdata`。用 `layout.py bcd BCD.flat BCD.userdata` 更新平铺启动项。维护虚拟机
   使用临时磁盘和唯一标记，通过 `tests/service.cmd` 对离线卷运行 ARM64 DISM。
   用 `tests/verify_media.py NTFS FAT BCD.userdata KIT TEMP` 检查已安装内容。
3. 依次使用 `layout.py boot FAT BOOT`、`layout.py disk NTFS DISK`、
   `layout.py payload BOOT DISK RAW` 和 `layout.py model RAW MODEL --record RECORD`。
   仅从记录读取几何信息，不打开记录中的设备路径。固件 FAT 分区为 318 MiB。
   用 `tests/miniport.py KIT/K60Ufs.sys MODEL` 对签名驱动进行故障注入。
4. 使用独立 qcow2 层，开启 QEMU 的 `ufs_mmio_write`、`ufs_exec_scsi_cmd`、
   `blk_co_preadv`、`blk_co_pwritev` 和 UFS 错误追踪。每轮正常关机后用
   `tests/audit.py RUN_DIR` 核对 `cow`、`scsi.log`、`initial.sha256` 和 5 个测试盘。
   `tests/guest.c` 和 `tests/guest.cmd` 只放在带有标记的测试副本。
5. 使用 Android `img2simg RAW SPARSE 4096` 和 `simg2simg SPARSE PIECE 805306368`。
   用 `tests/images.py BOOT_IMG RAW SPARSE MODEL RECORD SHIM FD DTB PIECE.*` 校验
   两份镜像、分段和容量。仓库不包含 PE、厂商固件、二进制产物、测试密钥或本地分区记录。

## 依据

- [K60 之前的只读验收](K60-WINPE.md#实机只读验收) 第 109–125 行记录了 SMMU 修复后
  的六个盘。[PlatformSec.c](../Silicon/Qualcomm/PalimaPkg/Library/PlatformSecLib/PlatformSec.c)
  第 40–50 行配置 SID。K60 的本地只读 GPT 记录第 283–295 行解释了 LUN 0 的
  64 项、8 KiB 表和备份间隙。这里使用该台机器的准确布局。
- 同 SoC 的 [UniXNU-pong 迁移说明第 16–18 行](https://github.com/AGXMX666/UniXNU-pong/blob/ffdad781cb16b42a1fb5c984f77998253b821d8c/migration/ipados18/README.zh.md#L16-L18)
  和 [第 50–59 行](https://github.com/AGXMX666/UniXNU-pong/blob/ffdad781cb16b42a1fb5c984f77998253b821d8c/migration/ipados18/README.zh.md#L50-L59)
  描述了 UFS 分区内的存储布局。在其板级配置、用户态和迁移脚本中没有找到对应的
  Windows Storport、单 NTFS 卷或 WinPE 实现。
- [Storport 初始化参数](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_hw_initialization_data-r1)
  和[端口配置](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_port_configuration_information)
  是带标签队列和同步模型的依据。[QEMU UFS 传输描述符](https://github.com/qemu/qemu/blob/v11.1.0/hw/ufs/ufs.c#L739-L801)
  及 [4Kn 逻辑盘](https://github.com/qemu/qemu/blob/v11.1.0/hw/ufs/lu.c#L432-L481)
  用于核对模拟器行为。
