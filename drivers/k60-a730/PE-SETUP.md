# Redmi K60 Adreno 730 平台初始化驱动

2026-12-13，`feat/k60-a730-pe-install`。只在电脑上构建和模拟。适用于
Redmi K60（mondrian、SM8475、Adreno 730v3）和 BYDJ PE V4.0.3 ARM64。
这一版验证到 GPU 管理单元（GMU）的启动数据准备阶段，尚无硬件渲染能力。

## 使用单文件安装器

带走 `out/winpe-performance/k60-a730/K60-Adreno730-PE-Setup-ARM64.exe` 即可。
本次成品 328192 字节，SHA-256 为
`701b203b4f8f6a7282604c753b6c925bf9772e1d5819132337611774c2f4d2b0`。
重新签名会改变哈希。仅供本机开发测试，内含本地微码，未发布这个二进制文件。

1. 在目标 ARM64 PE 中打开 EXE，点击 **安装并检查**。打开窗口时不会自动安装。
2. 安装器只接受唯一、在场、未绑定其他服务的 `ACPI\K60G0730`。
   如果同版服务已经启动，只读取状态。重复点击不会强制覆盖现有驱动。
3. 安装器校验并解压 `K60A730.inf`、`K60A730.sys`、`K60A730.cat` 和
   公开证书 `K60Test.cer`，回读后锁住文件，调用系统目录中的
   [DrvLoad](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/drvload-command-line-options?view=windows-11)。
   结束后清理本次创建的临时文件。若 Windows 已暂存驱动包，程序不会擅自删除驱动仓库中的内容。
4. 只有服务名、PnP 已启动状态、零问题码、目标实例的设备接口和版本化只读应答一致，
   窗口才显示内核驱动已运行。已加载时仍需区分下表中的准备阶段。

| 结果 | 含义 |
| --- | --- |
| 缺项 `0x5F8`，供电表缺失或无效 | 现用 `e449815` 的资源模板在模拟中的结果。3 段内存、1 个 IRQ，缺少 GMU、RSCC、PDC、GPUCC、SMMU、GMU AO 与额外 IRQ |
| 缺项为零，供电表已校验 | 仅在候选模板加合成 OEM7 的模拟中验证过。此时只在主机 RAM 中构造了 HFI 启动计划 |
| 设备问题码 52 或无法确认启动 | 检查设备问题码、窗口错误值及 `%SystemRoot%\INF\setupapi.dev.log`。未确认启动时不要根据设备名称认定成功 |

可选命令 `--verify` 仅校验 EXE 内的资源，`--extract "D:\K60-Driver"` 仅导出到
新目录。命令行返回 0 表示操作成功。没有静默安装入口。旧版
`K60-Adreno730-ARM64.exe` 仍用于检测图形 API 和导出开发组件。

### 签名及实际限制

SYS 和 CAT 只有本地测试签名。原版 BCD 没有发现启用测试签名的元素。
[Windows 代码签名策略](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-policy--windows-vista-and-later-)
和 [PnP 测试签名信任要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/installing-test-signed-driver-packages)
都可能阻止安装。安装器不导入证书、不改启动配置、不关闭签名检查、不重启。
未取得微软签名，未运行微软 InfVerif 或 Inf2Cat，未在真机上验证加载。

驱动按 System 类注册为按需启动的 KMDF 1.15 设备。保留原显示路径。
不映射硬件寄存器，不发出 DMA 或安全调用，不接管显示。真实上电还需要
板级时钟、电源域、复位、SMMU 隔离和 PAS13 认证服务。WDDM 显示微型端口、
图形内存管理、调度和用户态提交链仍未接通。Direct3D、Vulkan 和 OpenGL
均未获得硬件加速。已有[首次提交库](FIRST-SUBMIT.md)中的硬件写入路径没有链接进这个 SYS。

## PE 重启后保留内容的限制

本次没有改动 PE。原版 BCD 的 `device` 和 `osdevice` 都指向
`\sources\boot.wim`，重启会重新加载。微软的 [WinPE 限制](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/winpe-intro?view=windows-11)
第 80 行说明运行时更改会丢失。[WinPE 驱动加载说明](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/winpe-network-drivers-initializing-and-adding-drivers?view=windows-11)
第 53 行也指出硬盘平铺启动仍会丢失安装时的注册表更新。将某个驱动或软件提前放入
WIM 只能固定预设内容，无法满足用户要求的全部软件、文件和设置持续保存。

本地核对了与 `boot_b` 对应的 `e449815` 镜像，哈希见
[16 GB 预留区修订记录](../../docs/K60-WINPE.md#k60-预留区兼容修订版)。
固件卷中存在 GPU 标识，未发现 `QCOM24A5` 或 `MDRNUFS`。
该提交的 `Platforms/Xiaomi/mondrianPkg/mondrian.dsc` 第 284 行在启用
UEFI UFS 时排除了 Windows UFS 表。`Drivers/MondrianUfsDxe/UfsBlockIo.c`
第 197、276 行实现了只读块设备。原版 PE 内有 StorUFS，但
[Windows UFS 只读验收](../../docs/K60-WINPE.md#实机只读验收)用的是另一版固件，
六个 LUN 均离线、只读。不能从该试验推断当前版本可以写入内置系统盘。

若要求不依赖外接盘并可靠保留全部更改，后续方案是完整 Windows ARM64。
需要独立验证从 UEFI 向 Windows 移交 UFS、启动阶段 StorUFS 的 DMA 映射、
对预定测试卷的写入和跨重启回读，再确定内置 Windows 系统卷的空间和备份方案。
[微软 UEFI/GPT 部署要求](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/configure-uefigpt-based-hard-drive-partitions?view=windows-11)
第 46–53、76 行说明了启动分区和 NTFS Windows 卷的要求。现有 960 MiB FAT32
PE 启动卷不符合系统卷要求。当前工作区没有完整系统安装镜像。本轮未迁移系统、
改分区、开放 UFS 写入或创建会自动执行上述操作的脚本。

## 构建和复查

使用已按[图形移植说明](README.md)和[首次提交说明](FIRST-SUBMIT.md)准备的两个目录。
保留固定版本的 WDK、SDK、LLVM 19、LLVM-MinGW、zlib、原版 PE 导出、
六份微码以及 `bringup/checks` 中的资源表和模拟 OEM7。
另需 OpenSSL、osslsigncode 2.9、wimlib、Python 3.11 以上、
pefile、hivex、asn1crypto 和 Unicorn。将这些工具配置在 PATH 及 Python 环境中。

```bash
p="$PWD/out/winpe-performance/k60-a730"
d="$PWD/drivers/k60-a730/install"
media="$PWD/out/bydj-pe-v4.0.3/media"
fw="$PWD/out/winpe-performance/ddr16-reservations/k60-winpe-hw-8cpu-ddr16-r2.img"
python3 "$d/target.py" "$p" "$media" "$fw"
bash "$d/build.sh" "$p"
python3 "$d/check_package.py" "$p"
python3 "$d/test_driver.py" "$p"
python3 "$d/test_setup.py" "$p"
(cd "$p" && sha256sum -c pe-install/checks/setup.sha256)
```

`install/sign.sh` 首次生成本机专用测试证书。私钥仅在忽略目录
`pe-install/keys/`，不能复制进包或提交。使用 `build.sh "$p" --repack`
可重用已校验的同版驱动包。签名检查仅信任这张本地公钥，独立核对目录中
INF 原始字节及 SYS Authenticode 的 SHA-256。它不能替 Windows 做信任决策。

- 原版 PE 导入检查通过，SYS 13 项、安装器 85 项。驱动的 10 组 ARM64 用例覆盖
  真实回调、资源检查、固件损坏、内存分配失败、供电表错误、释放和只读请求。
  六份微码通过校验后，GMU 暂存 51 页即 204 KiB，HFI 队列另占 16 KiB。
- 安装器 22 组 ARM64 用例执行成品的窗口、线程和解压代码，使用上述驱动测试的
  状态字节。包括 BYDJ 标记、拒绝桌面系统、目标冲突、重复安装、签名拒绝、
  DrvLoad 成功但设备未启动、临时文件清理。Windows 服务与 WDF 调用均为模拟。
- 另复跑了原有 48 组首次提交模拟、8 组单文件工具模拟和基础图形测试。
  原检测工具在隔离目录重编译后与旧文件逐字节一致。

## 实现依据

- `install/driver.c` 第 31–124、125–186 行处理硬件 ID、PnP 生命周期与只读队列。
  对应微软 [PrepareHardware](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdfdevice/nc-wdfdevice-evt_wdf_device_prepare_hardware)
  和[设备接口](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/using-device-interfaces)。
  `install/setup.c` 第 19–199 行实现目标检查、DrvLoad 和状态确认。
- 复用 `kmd/validate.inc` 与 `kmd/first/read_power.inc` 第 1–23 行。
  微码来源与固定哈希见 [README](README.md) 和 `kmd/firmware.sha256`。
  `kmd/gmu.c` 第 1–62 行参考 KGSL `9ae3998` 的 `kgsl_gmu_core.c` 第 653–677 行及
  `adreno_gen7_gmu.c` 第 490–548 行。`kmd/hfi.c` 第 1–36 行参考
  `adreno_hfi.h` 第 11–39、365–373、418–490 行。
- 沿用[此前的参考资料](FIRST-SUBMIT.md#依据与许可)。社区 Adreno740-KMD
  `81469ff` 的 `src/ddi.c` 第 247–283 行仅用于理解 WDDM 资源管理。
  检查 UniXNU-pong `ffdad78` 的 `board.toml`、`userland/README.md`
  第 23、70 行、`scripts/` 和迁移说明后，未找到同类 KMDF 安装器或可持久保存
  整个 WinPE 的实现。
- `install/catalog.py` 根据独立生成的文件摘要组装测试目录。格式核对使用
  [WOA 公开目录样本](https://github.com/WOA-Project/windows_silicon_qcom_lahaina/blob/b15ff64d04a3b7ba3bc11d554f899c751ccf6435/Drivers/Audio/ADCM/qcadcm8350.cat)
  的 DER 偏移 62–128、133–406、792–1182，未使用其签名或驱动。
