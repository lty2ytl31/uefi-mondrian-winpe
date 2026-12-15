# K60 ARM64 供电和时钟诊断 0.4.0.9

用于 Redmi K60 mondrian 路线 A 的测试签名包。需要 OEM7 和完整 7 MMIO / 3 IRQ。
不包含 PE 或固件。未验证实机安装，仅确认后安装，不自动重启。请勿混用旧版 SYS。
仅在受控测试环境使用。探测会写入供电和时钟控制器，可能导致卡死，尚未实现撤销全部投票。

## V5 和 V6 增量更新

先保存当前工作，关闭旧检测窗口。将整个 ZIP 解压到同一目录，运行
`Update-CX.cmd`，确认后按 Y。使用 PE 已信任的同一张测试证书。
PnPUtil 可能仅暂存软件包。请核对设备管理器中的当前驱动版本为 0.4.0.6。
如果要求重启或仍为旧版，先记录返回值，避免重复重启。
从解压目录运行配套的 `K60-Screen-ARM64.exe`，原桌面快捷方式仍指向旧工具。
不更新触控、UFS、BCD 或固件。此包无法提供 WDDM 桌面加速。

## 读取结果

配套驱动加载后打开 K60-Screen-ARM64.exe，拍下底部完整两行。
P2 E5 表示以下某项不满足，W 后为窗口和 32 位寄存器索引。
只凭 P2 E5 无法判定具体哪一项，也不能推断 PAS 已经成功复位。

|窗口和索引|检查条件|
|---|---|
|W3 0x20401|GCC 0x81004 位 0 应为 1|
|W0 0x26417|GPUCC 0x905c 位 31 应为 0|
|W0 0x1f800|CM3 SYSRESET 应为 1|
|W0 0x1f980|HFI 状态位 0 应为 0|
|W0 0x1f8d0|GX 断电位 0 应为 1|
|W1 0x101|RSCC 忙状态应为 0|
|W0 0x1f993|GMU 到主机的中断屏蔽应读回全 1|
|W0 0x23b06|AO 屏蔽接受全 1 或本机实测的 0xff00003f|

V5 照片记录 P2 E5 R11/0 CP6 W0:0x23B06=0xFF00003F。
参考 KGSL 9ae3998 的 adreno_gen7_gmu.c 第 669–670 行及 kgsl_gmu_core.h
第 132–140 行。精确回读值来自实机，未假设其他读回组合也有效。
依据为 kmd/first/engine.c 第 65–69、86–125、285–287 行。
install/test_power.py 第 28–36、298–310 行在会话释放后核验故障报告。
UniXNU-pong 的 userland/README.md 第 23、70、94 行说明其未提供 GPU 驱动，
未找到可直接复用的 Windows 板级复位实现。

## 安全边界

旧版 c692053 的 install/board_provider.c 第 199–210 行忽略了安全调用结果。
当前 install/owner.h 第 12–17 行隔离旧版接口。install/board.c 第 129–134 行
选择专用探测接口，kmd/first/windows.c 第 137–152、317 行拒绝绑定 DMA。
因此本包配套提供者达到 P3 E6 即为预期停止点。此时不会建立新的 SMMU 流、
启动 CM3、提交渲染命令或调用 PAS。关闭探测租约只允许释放未发布给 GPU 的页。
完整路径仅在模拟提供者中测试。恢复硬件渲染前仍需真实复位、撤销映射和 DMA 排空证明。

## W4 预检结果

P3 E6 仍表示拒绝绑定 DMA。W4 为软件检查编号，等号后为子状态。
只有 W4:0x9=0x00000000 表示本次预检全部通过。仍未启动渲染。
1 为硬件能力，2 为上下文占用或 ASID 冲突。3、4、5 分别为 GMU 流、
故障状态、页表审计。6、7、8 是 GPU 对应检查。0xffffffff 表示无库错误码。
具体顺序见 kmd/first/smmu.c 第 96–160 行。采用原厂 mondrian.dts
3e34760 第 17282–17299 行的独立 GPU SMMU 窗口，检查仅在时钟通过后进行。

## V6 实测与 0.4.0.6

V6 的 0.4.0.5 画面显示 P3 E6 R11/0 CP6 W4:0x3=0x00000007。
ArmSmmu4K.h 第 11–14 行将 7 定义为 StateMismatch。
ArmSmmu4KStreams.c 第 13–25、55–62 行检查全局控制位及 EXIDS 是否一致。
照片没有给出 sCR0，无法确认究竟是 GFIE、故障报告、未匹配流策略、控制器使能还是 EXIDS。
没有找到可直接采用的 K60 Windows 板级交接实现。

新工具用十六进制显示 W4、CR0、ID0 和 F。V 是当前组已验证的流数，采用十进制。
F 为全局故障寄存器。阶段 1、2 未读取流信息时附加字段为零。
诊断模式根据实测 GFIE 选择流检查参数，再由库复查，不写 SMMU 控制寄存器。
真实绑定仍要求轮询模式。模拟使用的 0x002f0406 来自上述库注释，不能代替 K60 实测。
新版仍止于预检。若设备要求重启，先确认 B 槽状态。V6 启动前仅剩一次重试。

## 0.4.0.7 电脑端验证范围

V7 照片记录了 0.4.0.6 的预检结果。W4 为 9，状态为零，sCR0 为
0x002b0406，ID0 为 0x4c017e18，GFSR 为零，最后一组验证了四条流。
相同设备在本包的 K60Board 诊断接口下仍应停在 P3 E6。
板级服务目前缺少真实 PAS13 认证、独占中断管理、硬件复位及 DMA
排空证明。不要把诊断接口改名为完整接口，也不要用它释放活动页表。

完整 K60_BOARD_V2 合约下，驱动保留原轮询模式，并对上述精确组合
接受固件 GFIE。两个私有上下文仍轮询 FSR。驱动不写全局控制位，
也不清除其他设备的故障。首次故障使当前映射不可复用，回收仍依赖
板级复位。此处仅测试轮询检测，未实现实机中断服务程序。

初始化错误若 W4 含 0x10000000 标记，去掉标记后 0、0x20、0x48
分别表示控制、标识、全局故障寄存器。上下文 FSR 为该银行基址加
0x58。0x800 和 0x801 是两组流验证的软件编号。等号后显示采样值或
库状态，读取失败记为 FFFFFFFF。

用 install/test_driver.py、install/test_power.py、install/test_ib.py
运行带测试签名的 ARM64 SYS。v7 用完整模拟提供者，probe-v7 验证
诊断路径不写 SMMU。v7-partial 在第一个上下文启用后注入故障。
v7-gfsr、v7-cb、v7-drift、v7-id 分别覆盖全局故障、上下文故障、
控制状态变化和标识不匹配。ID1、ID2、外设响应及认证结果来自模型。
GMU、HFI、栅栏和离屏像素均为模拟验证。尚无实机首帧或桌面加速证据。

## 0.4.0.8 板级支持的边界

仅限电脑端开发。包含 K60Board.sys 和 K60A730.sys，测试签名。
现有 V7 固件、ACPI 和 PE 均未提供下述 K60_PLATFORM_V1 父栈服务。
本包不会凭借 OEM7、设备 ID 或预检成功就获得 SCM 或 IRQ 权限。
父栈返回 STATUS_NOT_SUPPORTED 时只开放原诊断路径，仍应看到 P3 E6。
接口无效或独占失败时拒绝上电。本包不能直接启用实机加速。

### 平台服务

install/platform.h 定义内核专用接口。install/board_provider.c 在 Prepare
查询下层驱动。接口须保持引用并保证回调有界。LIVE 查询不得阻塞。
CLAIM 的入参是本次请求编号，返回值必须是平台签发的独立、非零、
跨枚举不重复的授权编号。后续所有操作都绑定这个编号。提供方须真实
控制 SCM 时钟、DDR、RSC、GCC、ZAP 专用区、上下文和流。MASK_IRQ
需要按原始 GSI 和翻译向量独占、屏蔽并同步处理程序，直到反向释放。
PERMIT_READ 和 PERMIT_WRITE 只检查窗口访问是否安全，实际访问由
K60Board 执行。QUIESCE 负责阻止新事务并建立 RPMh 和 AHB 安全条件。
WAIT_ACK 参数单位为微秒。每次 halt 最多等待 1000 次，每次 100 微秒。
父栈必须执行硬复位保持、互连排空确认、撤销六条路由、两组上下文
失效和同步、恢复平台投票。不得用固定成功值或回显输入替代硬件确认。

PAS 回调仅允许子系统 13。发布 4 KiB 非缓存元数据、初始化、配置
保留区、发布段和认证按顺序执行。SCM 适配必须处理 SMCCC64 调用、
中断续调及有界重试。检查调用返回、传输状态和安全世界结果。涉及
安全世界后，回收还要求 PAS shutdown 成功。未实现通用 SMC 入口。
平台服务仍需针对目标固件实现和验证，不能直接套用其他 SoC 服务。

### 依据和测试

KGSL 9ae3998 adreno_gen7_gmu.c 第 743–757、1109–1190 行提供 GX、
RPMh 状态和恢复顺序。PongAdrenoZap.c 第 58–70、108–136 行定义认证
调用。UniXNU-pong 的迁移说明和 userland 无可复用的 Windows 父栈服务。
微软接口文档见 https://learn.microsoft.com/windows-hardware/drivers/ddi/wdffdo/nf-wdffdo-wdffdoqueryforinterface 。

用 python3 install/test_platform.py WORK 执行带签名板级 SYS 中的函数。
32 个场景含 15 种回收失败。另有 4 个场景从主 SYS 转发授权、发布、
认证和回收调用，验证首帧及失败时保留内存。模拟器提供父栈、寄存器、
安全世界和 GPU 响应。未运行真实 WDF 父栈枚举、物理中断或手机固件。

## 0.4.0.9 原生平台实验版

**电脑端开发包，当前 V7 仍只支持诊断。** 旧版主驱动与板级接口的说明
保留作历史参考。新代码位于 install/native.h、handoff.inc 和
board_provider.c。只有存在完整资源和可信交接时才使用内置服务。
V7 配套 boot_b 的 SHA-256 为
b17647767cb7e2b2556502785385c28ef231fbe5a0cca7ac7a86b76433368fd3。
它提供 7 个窗口、3 个中断和 OEM7。当前交付没有修改固件或 PE。

### 进入条件

acpi/GpuNative.asl 是独立的开发模板。它在原资源之外声明两个
QSMMUv500 TBU 窗口，起点为 0x03de9000、0x03ded000，长度各 4 KiB。
不得与原 GPU SSDT 并装。这些窗口的所有权和供电必须由固件保证。
V7 的资源布局继续使用原路径。新增 9 个窗口布局若缺少交接则停止。

K9GP 是本项目新定义的固件交接协议，原厂没有这张表。本版本实现了
消费端，未提供可发放真实授权的固件生产端。没有在镜像里放入测试表。
64 字节表由标准 ACPI 头和 7 个小端 u32 组成。版本 1，校验和为零，
要求系统仅有一份。偏移 36 为芯片 0x07030002，40 为所有权标志，
44 为平台非零且不可重用的代次，48 和 52 为 ZAP 区物理起点及长度，
56、60 为受平台固定的 MX、CX 票值索引。代次还用于首帧栅栏。
表校验和只检查传输完整性，不能证明所有权或安全调用权限。

仅在可信固件实际建立并维持下列九项条件后，才可声明相应标志。
禁止用静态常量填表来触发硬件操作。

| 位 | 固件须保证的条件 |
|---|---|
| 0 | 独占 GPU 和 GMU，冷复位，CX、AO、GPUCC 可访问 |
| 1 | PAS13、保留内存及 SCM 时钟专用，允许 EL1 原生 SMC64，调用与其他 SCM 使用方互斥 |
| 2 | 三路电平中断初始静默且独占，SMMU 全局中断由固件管理 |
| 3 | 两个 SMMU 上下文、ASID 1/2、六个流槽和相关页表完全专用 |
| 4 | GCC、RSC、TCS 和固定 MX/CX 聚合票值的独占或平台保留 |
| 5 | 互连带宽和 DDR 持续有效，允许停机时保持 CX 和复位 |
| 6 | 两个 TBU 已唤醒，可独占读写调试及事务捕获寄存器 |
| 7 | 平台已验证 GBIF 停止、双 TBU 停止及空快照足以证明该平台的 DMA 完成 |
| 8 | 交接仅限本次冷启动，撤销路由和复位后由平台负责下一次冷启动 |

未确认第 7 项之前，不能把 TBU 空位图视为 DDR 端写事务完成证明。
当前持有复位并保持固定票值，不支持降频、动态释放共享供电或热重启 GPU。

### 实现与验证

- 只允许 PAS13 初始化、内存配置、认证复位和关闭。编译进 ARM64 SMC
  指令。续调携带 x6，忙返回最多重试 20 次，最多执行 64 次调用。
  未完成的 WAITQ、未知正返回或续调耗尽均隔离，禁止并发关闭。
  循环上限不能阻止安全监控器本身不返回或不支持 SMC 时的处理器异常。
- 通过 KMDF 创建独占中断对象，逐一同步并屏蔽源。意外中断锁定错误。
  检查 10 个 RSCC 投票状态、AHB、CM3、GX 和 CX halt，读回 3 个
  GPUCC 复位控制位。两个 TBU 均须取得新的停止和捕获结果。任一位图
  非零则隔离。正常回收还要求撤销流、禁用上下文和完成 TLB 同步。
- 使用 install/test_native.py 执行签名 SYS。模拟 WDF、固件表、中断、
  互连、GPU 和安全监控器。在 ARM64 SMC 指令处拦截，未调用手机。
  Joined 将实际授权、认证结果与页表从一个模拟器转交给另一个模拟器。
  成功分支验证离屏回读，事务未完成分支验证不释放 DMA。模拟结果
  不证明 Windows 实际中断连接、固件认证成功、物理总线排空或显示输出。

依据包括本地原厂 DTS 的 GPU、GMU、GFX TBU 与 GX GDSC 节点，
KGSL adreno_gen7_gmu.c 第 714–758、1109–1190 行，和以下参考实现。

- [SMC 调用与续调](https://github.com/LineageOS/android_kernel_qcom_sm8450/blob/lineage-20/drivers/firmware/qcom_scm-smc.c)
- [V500 TBU 停止和快照](https://github.com/LineageOS/android_kernel_qcom_sm8450/blob/lineage-20/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c#L529-L695)
- [GX 复位](https://github.com/LineageOS/android_kernel_qcom_sm8450/blob/lineage-20/drivers/clk/qcom/gdsc-regulator.c#L264-L282)
- [WDF 中断启停](https://learn.microsoft.com/windows-hardware/drivers/wdf/enabling-and-disabling-interrupts)
