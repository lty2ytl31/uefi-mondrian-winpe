# K60 SM8475 · Stage 2.1 离线回放结论

**NO-GO。不得把这里的 MADT、IORT 或 CSRT 发布到真机。** 共享 SMMU 接管会改变启动盘和显示的现有路由。实测 IDR0 还排除了这次回放中 Windows 通用二阶段页表在本机上的适用性。项目 Stage 2.1 与 Arm 翻译阶段 S1、S2 是两个概念。

本目录只包含离线实验。没有生成启动镜像、驱动、安装脚本或涉及设备操作的命令。父镜像 a33774b7 与双容量基线保持原样。

## 六项门槛

| 项目 | 结论 | 直接证据 |
|---|---|---|
| 1. 表与平台选择 | 表解析通过，自动接管失败 | 288 B CSRT 可使内置入口设置 QC 标志，注册数仍为 0。1002 B IORT 的三个来源经显式回调解析正确。|
| 2. 完整链 | 条件回放通过，自动链失败 | 3 个混合声明场景按序进入五个目标函数。需外部指定接口模式和调度固件域，未找到本内核内置入口自行完成该链的证据。 |
| 3. 存储和显示连续性 | 失败 | 14 条发生编程的轨迹全部改变两者原有配置。未被接管的发现分支没有写入。|
| 4. RC 和 Wi-Fi 隔离 | 整体失败 | 策略 2 的 RC 持续拒绝。策略 1 使未匹配流直通。部分 Wi-Fi 方案发生重复匹配、显式旁路或要求不支持的 S2。|
| 5. 冷启动和恢复的 MSI | 消息生成通过，系统交接失败 | 18 个无 ITS 场景均生成 16/16。13 次冷路径和 14 次恢复路径走完 Phase 4 后复测仍为 16/16。没有模拟完整 Windows 引导、电源切换或外设中断投递。|
| 6. 受控 DMA | 分项通过，整链失败 | S1 单独实验验证绑定、失效、同步与注入故障处理。QC 模式 2 独立 S1 分配失败。原生 S2 页表 API 只能作为反例。|

## 输入与方法

- 以本地 ARM64 ntoskrnl.exe 10.0.26100.9457 为准，SHA-256 为 db0c8b367c1927eb4d39d922cb54da4621e9b3c241e2655d33c5ecd46719aa13。hal.dll 全部 76 个导出转发到内核。public PDB 按节和 RVA 定位，同名导出 3217 个中 3208 个 RVA 相同，未假设所有符号都精确。轨迹另列原始指令 RVA，私有子程序按最近公开符号加偏移显示。
- 使用 Unicorn 2.1.0，单 CPU，原始 PE 指令。内存分配、锁、注册、时间、表查询、映射、缓存维护等为宿主服务模型。缺失的 LDAPR 用等宽读取实现。没有改写 PE 文件或真实硬件。MMIO 是普通内存模型，读写追踪反映 CPU 发起的操作，硬件 W1C、RAZ/WI、异步响应、总线阻塞和真实缓存一致性不在证明范围。没有模拟安全世界。
- IDR0/1/2/7 和 sCR0 分别为 4C017E71、6000004B、00005111、00000024、00200406。113 槽，75 CB，4 KiB 寄存器页。只知道非安全视图。S2CR 未抄录的高位按 0 建模，空槽及无实测字段按 0 建模。CB5 的 TTBR、TCR、MAIR、两叶布局来自库存固件，页表池以 90000000 代替未知实址。三条实测初始记录如下。

| 槽 | SID / mask | CB | CBAR | CBA2R | SCTLR |
|---|---|---|---|---|---|
| 0 | 00E0 / 0000 | 74 | 00010000 | 1 | 18612300 |
| 3 | 2800 / 0402 | 3 | 0001F000 | 1 | 000000E0 |
| 4 | 1C01 / 0000 | 5 | 0001F300 | 1 | 00000027 |

前两者 SCTLR.M=0，仍有有效匹配和 CB 属性。不能视为空闲，也不能用改成全局 BYPASS 来证明行为一致。其余 CB、未报告权限及安全流的所有权未知。

## 表与原生路径

tables/ 中均为内存实验输入。MADT 732 B 只从库存表删除 20 B 的 0x0F 并改长度、校验和，保留原 24 B 的 0x0D。IORT 为 MMU-500、RC、两个 Named Component。采用本地 stock DTS 的全局 GSI 97 和前 75 个上下文中断作为假设，无 MSI 或 ITS 转发节点。段 0 RID 0100 唯一匹配 1C01，五个其他查询均拒绝。UFS0 匹配 E0。MDP0 仅是实验名，未验证 AML 与 PnP 绑定。掩码 0402 精确展开为 2800、2802、2C00、2C02。SmmupV2ReadCurrentConfig 比较 mask 与 count−1，单个 2800 返回 C0000225，数量 403h 能定位槽 3，但绝不能把中间 1027 个连续 SID 都交给显示。Type 1 实验的内核实际重组出 SMR 84022800。

CSRT 从 Kailua 结构提取 QCOM Type 4/Subtype 1 格式，重建为一个单元、六个单 SID 记录，三组 CB 分别为 74/3/5，未移植另一 SoC 的时钟或电源地址。组号、类型、标志为假设。CSRT-qc 为 Type 2、flags=1。mix 仅 Wi-Fi 为 Type 1，plain 清除 Type 2 的初始化标志，scan 用 Type 1 加 flags=2，bad 改描述符子类型。其余文件按场景名对应。没有 CSRT 的对照不向回放提供该表。

- 真实入口 HalpIommuRegisterBuiltinPlugins +80h → ExtDiscoverSmmu。后者 +18h 将全局接口模式设为 1，+74h 写 QC 识别结果，+78h 在匹配时直接跳过 IORT。无 CSRT 或子类型错时进入 SmmupProcessIortTable，其 +130h..138h 在模式 1 跳过 Type 3。均返回成功但无控制器。静态 xrefs 只覆盖常见直接引用，不能排除其他加载器、扩展或运行时入口。
- 名含 model 的实验独立启动。除 raw 外，完成上述发现后，显式把接口选择参数 SmmupInterfaceMode 设为 2 再调用原生 IORT 解析器。全局接口选择与 ConfigureSettings 的策略值是两个不同量。raw 则从 PE 初始模式 0 直接解析，未运行内置发现。两种都是条件实验。未预填任何 Windows 保留位、设备链、槽、CB 分配或软件影子。全部由原生回调产生。FW1/2/3 表示宿主在 Phase 2 和 3 之间依次调用三组固件域初始化。调用者提供 OS 域输入，不代表真实 PnP/HAL 会提出这些请求。
- 在 qc-model-fw-mix 中，Phase 2 的 QcCreateInitDevices 进入 QcGetFirmwareSourceIdAttributes，随后 FW3 从 SmmuV2QcInitializeFirmwareDomain 内部进入 SmmupV2AttachDeviceDomain，返回地址 RVA 4B8598，Phase 3 进入 SmmupV2EnableIommu。五函数次序已按日志断言，前两个调用处理的是 UFS 和显示条目。Wi-Fi 的 Type 1 attach 不代表同一个设备经过全部五个函数。纯 Type 2 的三次 FW 初始化虽返回 0，却没有对应 attach。
- scan 中从 RVA 4B7544 真实扫描了 113 槽。4B7574..4B7584 的 CBAR.TYPE 过滤只考虑 0、3，实测三条都是 1，全部跳过，Phase 2 返回 C0000225。普通 Type 2 记录可占用 CB 分配位，但未自然形成保留原匹配所需的影子状态。另试 CreateDevice flags=4，plain 下 UFS 与 Wi-Fi 可获取原槽，显示四段请求返回 C000000D。最终槽 0 和 4 变成显式 BYPASS。

## 逐笔审计

logs/*.tsv 记录从 0 计的全局 index0、阶段内 n0、PC RVA、符号、相对 15000000 的偏移、写宽与新旧值，以及每笔后七个 SID 的匹配结果。星号表示相对于初始寄存器的路由或 CB 差异，绝不等同于已验证翻译。deny 表示配置为拒绝，OPEN 表示未匹配直通或显式 BYPASS，CONFLICT 表示多重匹配。matrix.tsv 的计数是写后快照数，不是时长或 DMA 请求数。audit.py 在线采样，verify.py 用按位 OR 的等价匹配算法独立复算。轨迹含全部 CPU 写，初始装载和模拟硬件故障注入不计作内核写入。

| qc-model 各 Phase 3 内 n0 | 指令 | 写入与后果 |
|---|---|---|
| 0 | SmmupV2EnableIommu +6C | sCR0 ← 201E36，USFCFG 维持 1。legacy 策略 1 写 201A36，立即对 1C00 开放。|
| 2 / 5 / 6 | 同函数 +C8 | +800 / +80C / +810 清零。槽 0、3、4 依次失效。软件条目的保留字节为零。 |
| 118 / 120 / 189 | SmmupV2ConfigCb +30 | +100C / +1014 / +1128 改成 20000。CB3、5、74 没有已绑定的域指针。 |
| 196 / 202 / 204 | SmmupV2ConfigSmr +8C | +C00 / +C0C / +C10 写 20000 即 FAULT，+9C 再写无效 SMR。 |

qc-model 冷与全阶段恢复各为 0/0/0/428/0 笔。对照 qc-model-fw-mix 的危险窗口更早。FW3 第 14 笔（n0=13，全局 index0=39）在 RVA 4BA20C 将 S2CR0 从 4A 写成 2，旧 SMR0 仍匹配 E0，已经把 UFS 改指新 CB2。下一笔 +800 写 80001C01，与槽 4 重复匹配。此时未进入 Enable。冷 Phase 3 后 Wi-Fi 重新出现在槽 0，UFS 和显示仍丢失。全阶段恢复重建空软件表，再清掉该槽。只重入 3/4 的 retain 对照也有清槽窗口。fresh 从测量值直接调用恢复参数。三种调度是互补测试，未声称真实恢复顺序。

## MSI 与 DMA

原 MADT + 实验 IORT 的 positive 对照使 LPI 与 ITSRequired 都为 1，并映射 ITS。去掉 MADT ITS 的实验走 HalpGic3DescribeLines 的 [800,816) 注册，HalpGic3GenerateMessage 从模拟的已分配线输入计算出全部 17110040 / 0320..032F。没有对 17110040 做实际读写。未证明端点投递、CPU ISR、系统休眠唤醒或 MSI 资源真实分配。

IDR0 的 S1TS=1，S2TS=NTS=0。Windows 解析器 +704h..73Ch 也只设置三类能力中的 80h，控制器能力值为 2282h。Arm IHI 0062D.c 本地文本 6479–6487、9374–9389 行说明不支持的 S2-only CB 配置不能产生受支持的翻译。IDR2 支持 36 位输出与 4 KiB 粒度，现有 DMA4K 使用的 PASize=0 仍限 32 位。

1. qc-model-s1 在 Phase 3 前请求独立 S1，域类型 0、翻译配置 2、无父域，SmmuV2QcAllocateDomain → SmmuV2AllocateDomain +40h..4Ch 在接口模式 2 返回 C0000001。仅对该调用形态下结论。
2. raw-model-s1-retain 在通用解析器初始模式下，原生 CreateDevice/Attach 在已经破坏平台路由后选择 CB0，CBAR 10000、TCR2 38011、SCTLR 61。s1.py 以模拟的三级 S1 页表将 IOVA 40400000 映射到 PA 123456000，验证只读、读写、边界和 36 位溢出，未开放 GICD、MBI、GICR 或页表页。撤销后保留模拟旧 TLB 作负对照。内核四次写 CB+618、全局 +70 并读 +74。注入 400/402 至模拟 FSR，内核登记的上下文处理例程 RVA 4BA760 在传入 CB 索引时分别返回 0/1，后者给出 SID 1C01、FAR 40400000 和正确设备。GSI 129 为模型推定。缺页由软件 walker 判断，故障由宿主注入，未验证物理故障发生或中断接线。
3. mix-dma 用真实 HalpIommuInitializeDmarPageTable、MapLogicalRange、UnmapLogicalRange 与 SmmuSl PTE 例程建表，覆盖高 PA、跨 2 MiB 边界两页、读/写/读写、未映射地址、撤销及六轮 VMID 失效与同步。状态序列 1/1/0 为模拟响应。S2-only CBAR 与 S2 描述符不适用于该 IDR0。这些调用连同所有 FW 的 S2 域输入都是反事实测试，寄存器写只说明代码会尝试何种配置，不能据此判定硬件可行。没有验证 qcwlan 的实际 Windows DMA 分配。

## 工程决策与复验

保留双容量 MSI16-461G 的现有平台策略，不发布实验表，不开隐藏桥 BME，不加载 WLAN。下一步应离线寻找真实加载器或受支持的 S1-only 控制器入口，要求无任何人工模式选择即可建立受限 Wi-Fi 域，且 UFS、显示始终不被改写。其次验证 4 KiB 粒度下 MBI 页其他偏移与可选 INTID 的访问约束。现有 CB5 未映射 MBI，不能开放主 GICD 或整片内存。没有满足以上门槛前，真机仅建议收集现有版本的只读资料，尤其是完整 S2CR 高位、各启动阶段所有权、实际 ACPI 设备路径与启动加载的 IOMMU 模块。

公开版的输入与回放步骤见 [复现说明](../README.md)。[验证摘要](evidence/verification.txt) 和 [写轨迹汇总](evidence/matrix.tsv) 保留了原实验结论。positive 仅核对 ITS 发现，未纳入 SMMU 轨迹矩阵。
