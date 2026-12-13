# K60 Adreno 730v3 的首次命令提交

**本页记录首次提交静态库开发包。** 该库不能直接安装到 Windows。
后续的 [PE 安装器](PE-SETUP.md) 在 KMDF 平台驱动中复用了这里的内核代码。
[上电和首次写回](POWER.md)说明当前 D0 接口和供电条件。
适用目标为 16 GB Redmi K60
（mondrian、SM8475、`0x07030002`）和 BYDJ PE V4.0.3 ARM64。当前手机
`boot_b` 的 `e449815` 固件只能让 PE 枚举 `ACPI\K60G0730`。本轮没有启动手机、
给真实 GPU 上电、改 PE、安装驱动或写 U 盘。

核心产物为 `work/artifacts/kernel/k60-first-submit.lib`。开发包根目录
`REVISION` 指向[完整仓库分支](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/feat/k60-a730-first-submit)
的一个提交。包内有库对应的源文件、上游输入、编译及测试脚本，另有相关固件代码摘录。
固件的整体构建需要完整仓库及其子模块。

## Windows 内核路径

1. `kmd/first/windows.c` 第 169–308 行实现 `A730FirstStart`、`A730FirstRelease`，
   电源表读取已移入 `kmd/first/read_power.inc`。调用方要在 PASSIVE_LEVEL
   串行调用，使用全新且驻留的上下文。
   先检查转换后的资源、六个固件的 SHA-256、板级独占权和 PAS 服务。
   电源表必须来自唯一的 `OEM7` 表。仅映射 GPU 所属的五段寄存器区。
   当前实机 ACPI 缺少若干范围和中断，按同样资源运行测试的缺失位为 `0x5f8`。
2. `kmd/first/engine.c` 第 86–284 行准备 SQE、GMU 与 HFI，配置 CX 时钟，
   确认 CM3 处于复位状态，启动微控制器并轮询应答。命令顺序是 4、3、14、30，
   取得 OOB 控制权后才发送 10。检查 GX 状态后才进入命令处理器初始化。
3. `kmd/first/smmu.c` 第 16–139 行分别构造 GMU 和 GPU 的页表。
   九块 DMA 内存和两个页表区必须互不重叠，排除 AOP、ZAP 和认证元数据。
   32 位认证调用限制元数据在 4 GiB 以下。只接受平台交付的六个独占路由槽位、
   空闲上下文和已授权的 ASID。已有其他映射、路由冲突、故障或页表变化都会停止尝试。
   不执行 SMMU 全局复位。该模型要求 4 KiB 页、物理地址不高于 36 位。
4. `kmd/first/cp.c` 第 104–164 行只发固定的三组包。第一次等待
   `CP_ME_INIT` 排空且设备空闲。接着必须经平台完成 PAS13 对 ZAP 的认证，
   第二次转换工作模式，第三次执行 `CP_MEM_WRITE` 和时间戳写回。
   核对读写指针、空闲状态、独立标记、完成序号与最终页表。没有跳过认证的路径。
5. 已触及时钟或设备后，成功和失败都保留映射和缓冲区。只有平台确认已复位、
   路由已撤销且 DMA 停止后才能释放。调用方必须保持板级服务、认证预留区及固件
   有效到释放结束。不得在同一个上下文重试。没有接受用户提交命令的接口。

## 固件供电数据

- `MONDRIAN_A730_PROBE=1` 单独构建只读预检菜单。原有 GPU 表仍是 3 段内存和
  1 个中断。`MondrianBootActions/GpuPreflight.h` 第 9–94 行验证保留区并显示电源表摘要。
- `MONDRIAN_A730_RESOURCES=1` 生成另一套固件，两个选项互斥且默认关闭。
  `WinPeAcpiTables.inf` 第 15–16 行只选一张 GPU SSDT。实验版采用
  `acpi/GpuResources.asl` 中 7 段内存和 3 个中断。所有其他静态 ACPI 表与
  `e449815` 相同。声明资源不会授予共享时钟、SMMU 或可信固件的控制权。
- 完整 16 GB 布局生效时，`WinPeDdrAcpiLib/GpuPower.h` 第 9–59 行检查
  两个唯一的保留区，读两遍命令数据库。数据稳定且可解析才发布 2048 字节的
  `OEM7` 表。`kmd/first/power_table.c` 第 41–90 行只保留 `gfx.lvl`、
  `mx.lvl`、`cx.lvl`、`SH0`、`MC0`、`ACV`、`CN0`，不在 Windows 中映射
  原始 128 KiB 数据库。校验 ACPI 头、芯片号、版本、校验和、CRC32 并重新编码比对。
  这些检查用于检测损坏，平台信任仍由调用方提供。没有实机数据库快照。

## 验证结果与限制

| 范围 | 电脑端结果 |
| --- | --- |
| ARM64 内核代码 | 将静态库链接到仅供 Unicorn 的 WDK 测试程序。当前源码 50 组测试通过，其中 2 组按 32 位和 64 位认证调用约定模拟成功，48 组检查失败退出 |
| 命令与 DMA | 测试模型遍历实际生成的页表，解析环形缓冲，核对三次写指针 10、12、23。硬件回复、认证结果、DMA 写回和时间由模型提供 |
| 失败路径 | 缺少资源或独占权、供电表异常、分配失败、时钟和握手异常、路由占用、页表变化、PAS 拒绝、读指针超时、过期序号和错误写回均被拒绝 |
| 固件 | 两个配置各通过 35 组 DDR 测试。对同一组合成输入，链接后的 BDS 和 WDK 代码生成相同的 OEM7 表。另 6 种数据采集异常均未发布表，SRAT 保持不变 |
| PE 依赖 | 原版 WIM 中找到当前测试映像的 14 项内核导入，含 HAL 转发。两套独立解压的 SDK 和 WDK 编译出逐字节相同的静态库 |

测试没有模拟完整的 Windows 内核，也没有执行 GMU 或 SQE 微码。
实机尚缺可信的板级服务提供者，包括系统电源与 GCC 时钟、PAS13 调用及发布屏障、
SMMU 独占资源分配、复位和停止确认。`kmd/first/windows.h` 第 7–19 行列出契约。
约 16 MiB 的连续 GMU 内存有分配失败风险。没有 WDDM 驱动注册、完整调度、抢占、
故障恢复和显示输出。没有 `.sys` 或安装 INF。成功的模拟写回不会将 WDDM 设为就绪。
Direct3D、Vulkan、OpenGL 均无实机硬件渲染结果。

## 在电脑上复现

开发包解压后进入 `source/`，把 `work` 指向同级 `work/`。完整仓库则可用
`work="$PWD/out/winpe-performance/k60-a730/bringup"`。使用 Linux、Clang/LLD
和 llvm-ar 19、Python 3.13、pefile、Unicorn 2.1、iasl、acpiexec。准备阶段只下载
已固定哈希的 SDK 与 WDK 10.0.28000.3231。构建库不需要真实固件。

```bash
set -eu
d="$PWD/drivers/k60-a730"
work="$(realpath ../work)"
python3 "$d/prepare.py" "$work" --kernel-only
bash "$d/kmd/build.sh" "$work" --first
```

执行模拟测试需要另备 `kmd/firmware.sha256` 对应的 6 个文件，置于
`$work/firmware/`。本次使用[社区提取的 mondrian 固件](https://github.com/TheMuppets/proprietary_vendor_xiaomi_mondrian/tree/3535868a024688fb69067e1e2c701935210f8d68/proprietary/vendor/firmware)，
未与手机上的文件作比对。检查 PE 依赖另需 wimlib-imagex 和原版 `boot.wim`。

```bash
bash "$d/tests/first.sh" "$work"
python3 "$d/tests/kernel_pe.py" "$work" "$wim"
```

固件测试从完整仓库根目录执行。使用仓库 README 第 29–82 行的构建环境及
打包方式，保留基础参数并追加 `-D MONDRIAN_WINPE_CPUS=8 -D MONDRIAN_WINPE_HW=1
-D MONDRIAN_WINPE_DDR16=1`，再单独加上方两个选项之一。各自产物位于
`Build/mondrianA730ResourcesPkg` 和 `Build/mondrianA730ProbePkg` 的
`DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd`。使用各自的 boot v4 文件进行以下检查，
需要 dtc。检查仅解析本地文件和模拟 ARM64 代码。

```bash
python3 scripts/test-winpe-ddr16.py "$resource_image" --a730-work "$work"
python3 scripts/test-winpe-ddr16.py "$probe_image" --a730-probe
```

## 依据与许可

- [高通 Linux KGSL 的 CP 初始化](https://github.com/qualcomm-linux/kgsl/blob/9ae39989ab1fe8e2bbcbd5245a0dc1e353e72473/adreno_gen7.c#L250-L325)
  及同文件第 1168–1191、1258–1341 行，`adreno_gen7_gmu.c` 第 1594–1675、
  2294–2354、2425–2460 行，`adreno_gen7_ringbuffer.c` 第 184–192 行，
  `kgsl_gmu_core.h` 第 118 行。这里只参考公开实现。
- [社区 Adreno740-KMD 的启动路径](https://github.com/SharkyWoA/Adreno740-KMD/blob/81469ff50e14d7047e2acfa1d3461534cab6bdfd/src/hw.c#L2917-L2959)
  和第 1550、2024、2143–2169、2988–3056 行，以及 `src/ddi.c` 第 247–283 行。
  参考 WDDM 回调和资源寿命。保留 730 的 2 MiB GMEM 和认证次序。
- [K60 原厂设备树](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L67-L70)
  第 67–70、133–136、769–772、17282–17301、17560–17721、17766–17804 行，
  本仓库 `MemoryMapLib.c` 第 20、34 行。`UniXNU-pong` 的 `ffdad78` 中检查了
  `board.toml`、`userland/README.md` 第 23、70、94 行、`scripts/` 和迁移说明。
  未找到 K60 的 Windows 实现或相同的 OEM7 传递方式，后者是本项目的实验接口。
- [SM8475 冷启动参考](https://github.com/mzyxsl/UniXNU-mondrian/tree/76552b88441757defce4080a241c2f0ea7464538/drivers/PongAdreno)
  中 `PongAdrenoPlatform.cpp` 第 196–294、332–378 行，`PongAdrenoGmu.c`
  第 94–172、188–274 行，`PongAdrenoCp.cpp` 第 213–267、274–389 行，
  `PongAdrenoCpProfile.h` 第 1125–1253 行，`PongAdrenoClocks.c` 第 103–155 行，
  `PongAdrenoZap.c` 第 72–132 行。`ArmSmmu4K` 子目录的 `ArmSmmu4K.c` 第 99 行、
  `ArmSmmu4KProgram.c` 第 86–144 行、`ArmSmmu4KStreams.c` 第 55–117 行和
  `ArmSmmu4KAudit.c` 第 159 行为隔离和审计依据。其 `porting.toml` 第 332–354 行
  仍将启动设为可选，不能视为本机的验证结果。
- [微软寄存器映射接口](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/dispmprt/nc-dispmprt-dxgkcb_map_memory)、
  [连续内存分配接口](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-mmallocatecontiguousmemoryspecifycache)
  和[固件表标识与重名行为](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/aux_klib/nf-aux_klib-auxklibgetsystemfirmwaretable)。
  WDK `dispmprt.h` 第 1850–1861、1907–1914 行和 `wdm.h` 第 29599–29617 行。
- `kmd/first/inputs.py` 固定了 16 份上游文件的 SHA-256。构建时把 PAS 地址替换为
  明确的 64 位常量，以免微软 ABI 把高位为 1 的枚举地址符号扩展。原始文件随包保留。
  集成静态库含 GPL-2.0-only 的命令处理与寄存器资料、BSD-2-Clause-Patent 的时钟和
  ZAP 代码、MIT 的页表代码。各文件的 SPDX 声明及许可证随来源保留。
  包内不含 Adreno 微码、微软二进制、PE、启动镜像或测试 DLL。
