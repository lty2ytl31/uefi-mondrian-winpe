# BYDJ PE V4.0.3 ARM64 的 NTFS 平铺副本

2026-12-14。测试环境为电脑上的 AAVMF、QEMU TCG、Cortex-A76、GICv3 和虚拟 NVMe。
测试时不接宿主盘、手机、网络或外部 U 盘。只发布源码和流程，镜像、厂商文件及密钥留在本机。

## 两种启动方式

- RAM 版沿用原来的 EFI 文件、`boot.sdi` 和默认加载器的
  `\sources\boot.wim`。驱动与应用已在 WIM 内，运行中改动在重启后丢失。
- 平铺版的独立 GPT 虚拟磁盘由 260 MiB FAT32 ESP 和 8 GiB 可写 NTFS 组成。
  ESP 带 `\EFI\Boot\bootaa64.efi`。BCDEdit 将默认加载器的
  `device` 和 `osdevice` 设为同一 NTFS 分区。保留 `winpe Yes`。
  两个设备描述符都含磁盘及分区 GUID，均不引用 WIM。进入桌面后仍显示为
  `X:`，本次测试的文件在 NTFS 上。没有修改其他盘的 BCD。
- 电脑可以把这份 VHDX 作为 ARM64 UEFI 虚拟机的系统盘。建议使用写入副本。
  保留 GPT 标识，避免同时连接原盘和克隆盘。不要把整个虚拟磁盘写进手机分区。

参见微软 [WinPE 平铺启动](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/winpe-install-on-a-hard-drive--flat-boot-or-non-ram?view=windows-11)
和 [WinPE 限制](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/winpe-intro?view=windows-11)。
[K60 的 UFS 实验](K60-WINPE.md#实机只读验收) 第 109–125 行记录了修复
SMMU 后通用 StorUFS 的六盘只读实测。现用手机固件仅在 UEFI 阶段只读访问 UFS。
[单分区 UFS 方案](K60-UFS-BOOT.md) 使用另一个 4Kn 镜像副本和专用固件。
其内置盘读写在 ARM64 虚拟机通过，尚未用手机测试。
在 UniXNU-pong 的板级配置、用户态说明和迁移脚本中没有找到对应的 WinPE 实现。

## 系统与设置

原版 `startnet.cmd` 调用 wpeinit，`winpeshl.ini` 运行命名、设备初始化与桌面启动器。
`Shutdown.bat`、`Restart.bat` 第 1 行只调用 wpeutil。未发现重启时还原整个盘的启动脚本。
`WinPE initialization.ps1` 第 76–79 行重新导入初始配置，`StartUp.cmd` 第 11、23–25、
42、50–53、57 行会触发清理或覆盖，`StartAllBack.ps1` 第 21–35 行涉及会话值和权限。
平铺副本在 wpeinit 后通过 winpeshl 运行独立的 `K60Persist\Prepare.cmd`，
先执行默认设置，再合并历史值，随后使用原版启动器进入桌面。
停用旧会话清理、覆盖已有浏览器配置及 ImDisk 脚本自删除，保留原始备份。
在 `K60Persist\boot.log` 检查准备结果，在 `K60State\status.log` 核对
restore、watch 和 save 三项。只在隐藏的 PowerShell 里调用保存器时，
桌面虽能启动，却只记录关机保存。改成显式初始化后重新验证了三个阶段。

- `X:\K60Persist\Files` 和 `Apps` 适合存放文件和便携程序。普通 NTFS 目录也可写。
- 默认 SYSTEM 桌面中的 `K60-Save.cmd` 立即保存。专用 `K60-Restart.cmd` 和
  `K60-Shutdown.cmd` 在退出前检查保存结果。后台在启动约 45 秒后保存一次，
  随后按 45 秒周期检查通知。突然断电或绕开专用脚本退出可能丢失最近的设置。
- [保存器](../scripts/winpe-flat-state.c) 第 18–27、41–94、96–212、216–293 行
  限制为已标记的本机 NTFS WinPE 和 SYSTEM 用户。只合并 HKCU 的 Software、
  Control Panel、Keyboard Layout、Console、Environment 和可访问的应用厂商子树
  （包括 WOW6432Node）。不写回整个系统 hive，不复制 ACL、符号链接、SessionInfo
  或保护项。机器级 Microsoft、Classes、Policies、系统服务、驱动、账户和启动配置不在恢复范围。
  合并值不保证重现对默认键的删除。其他登录账户、COM 注册、厂商服务、安装器和许可证依赖
  必须分别验证。不能承诺所有软件都像安装版 Windows 一样工作。
- 快照在 `%SystemRoot%\System32\config\K60State`，含上一版与状态记录。
  [RegLoadAppKeyW](https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regloadappkeyw)
  对内部安全描述符有一致性要求。直接保存整个用户软件树曾返回 1009。
  当前程序复制数据到独立应用 hive，重新打开验证，再替换现用快照。
  出现受保护的子项时只记录跳过数。快照可能含用户隐私，不要上传。

源系统中有 `Control\WinPE`、`SystemSetupInProgress` 和 winpeshl。
本次离线和运行时查询没有取得独立 `Control\MiniNT` 键的证据。
保留 PE 模式，未尝试删除 MiniNT。无同步的两次启动实测文件和程序留存，
HKCU、HKLM Software、HKLM System 三个新值均未原生保留。
加入保存器后在另一份临时磁盘进行两次启动，手动保存与自动保存均成功。
7 组设置恢复，跳过 1 个受保护子项，嵌套用户字符串、控制面板 DWORD、
64 位应用二进制值与 32 位应用字符串均读回。主动损坏一个厂商快照后从上一版恢复。
保留的程序也成功运行。测试脚本和故障数据未打入交付镜像。
最终 VHDX 使用写时复制层启动。全新系统的第一轮恢复返回 0，启动监听后约 46 秒
自动保存 8 组设置，再次自动更新也返回 0。脚本尊重受限子项原有的权限。

## 离线安装与复查

1. 从原版独立复制启动文件，校验 WIM 和 BCD。仅在目标副本中放置
   `K60GPU` 包、Root 与 TrustedPublisher 测试证书、Khronos 驱动清单。
   两份 BCD 的默认加载器均启用测试签名，未改宿主机。测试签名受系统启动策略约束。
2. 用另一份一次性 ARM64 PE 启动虚拟机，对单独标记且处于离线状态的目标 NTFS 执行
   [DISM 添加驱动与查询](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/add-and-remove-drivers-to-an-offline-windows-image?view=windows-11)。
   `/Add-Driver`、`/Get-Drivers`、`/Get-DriverInfo` 均返回 0，未使用强制安装。
   发布名 `oem0.inf`，版本 0.4.0.0，匹配 `ACPI\K60G0730`。对照 FileRepository、
   CatRoot、INF、SYSTEM 中的 DriverDatabase 和按需启动服务。Windows CertUtil
   确认两个证书库。只使用开发证书，见[测试签名说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)。
3. 先捕获已服务的 NTFS，排除服务日志和目标标记，保留原版 ARM64 WIM 启动索引 1。
   生成 4096 字节逻辑扇区的 RAM 版 FAT32。平铺版从另一个副本生成，保留文件权限。
   两份镜像检查包和用户态文件，图形库均放在应用目录，不替换系统 DLL。
   [GPU 工作范围](../drivers/k60-a730/BO-IB.md) 仅覆盖受校验的 R2D 流和模拟回读。
4. 平铺版使用 [布局工具](../scripts/winpe-flat-layout.py) 第 24–119 行，
   只接受哈希匹配的原版脚本树及尚不存在的输出目录。以 LLVM MinGW 构建并生成覆盖文件。

```bash
aarch64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror -static \
  -municode -mwindows -fstack-protector-strong \
  -Wl,--dynamicbase,--nxcompat,--high-entropy-va,--no-insert-timestamp \
  -o K60State.exe scripts/winpe-flat-state.c -ladvapi32 -luser32
python3 scripts/winpe-flat-layout.py "$extracted" K60State.exe "$new_overlay"
```

`extracted` 包含从原版只读提取的 `Program Files` 脚本及 `Windows/System32/winpeshl.ini`。
覆盖目录只供可写 NTFS 平铺副本使用。在独立副本里测试重启，核查
`K60State\status.log`，并用 `qemu-img check` 和 `qemu-img compare` 复查虚拟盘。
