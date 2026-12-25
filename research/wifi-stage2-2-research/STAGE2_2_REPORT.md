# K60 SM8475 · Stage 2.2 离线研究

**工程决策：继续双容量 MSI16-461G、BUS1、无共享 SMMU IORT/CSRT 的路线。优先验证独立 PCIe0/S1 管理器与可协作的设备驱动。当前不具备开放桥 BME、映射 MBI 整页或加载 qcwlan 的条件。**

## 路线对比

| 路线 | 判断 | 决定性依据 |
|---|---|---|
| 内置 SmmupV2 自动接管共享控制器 | 排除当前实现 | 6 组自动发现均注册 0 个控制器。Stage 2.1 强制进入后破坏 UFS、显示路由 |
| 仿 sheng，用独立 PCIe DXE、定制 ACPI 和 WCN7850 helper | 借鉴职责划分 | SM8550 的表和 WCN7850 不能证明 SM8475 的 S1-only 接管安全 |
| 仿 elish，用平台驱动负责电源、复位和 PCIe0 SMMU | **首选原型** | 保持 Windows 不接管共享 SMMU，平台驱动仅管理 Wi-Fi 这一域。仍需设备驱动明确交付缓冲区和生存期 |
| 原版 qcwlan 加普通电源驱动或透明过滤器 | 暂不可交付 | 供电不提供 DMA 页清单，截到 CommonBuffer 也未覆盖所有 SG、物理地址和撤销路径 |
| 全 RAM 恒等映射、全局旁路、直接开放门铃页 | 否决 | 不满足最小授权，分别存在跨设备内存访问和中断注入风险 |

社区对照按用户提供的两个已运行案例。sheng 的 ShengPcie0Dxe、IORT/MCFG/CSRT/SSDT 和 QcomWcn7850，elish 的 UEFI 初始化、02_elish-pwr 和 03_WLAN_QCA6390，均支持分层设计。这里没有独立核验其源码、实际页表、DMA 生命周期或中断 ACL。即使 elish 同用 26300.9457，跑通也不能推出它采取了逐缓冲区隔离，或其电源驱动能直接服务 K60。

## 1. 内核入口和策略

本地 ARM64 ntoskrnl.exe 10.0.26100.9457，SHA-256 为 db0c8b367c1927eb4d39d922cb54da4621e9b3c241e2655d33c5ecd46719aa13。复用 logs/base.log、plain.log、qc*.log、kernel.log、SmmupInterfaceMode.log 及上一阶段 RESULTS.md 第 47–64 行。Unicorn 执行原 ARM64 指令，外部服务和硬件使用模型。

- 实机 IDR0 4C017E71 只有 S1，113 个 SMR、75 个 CB。须保持 SMR0 00E0→74 和 SMR3 2800/0402→3，包括 2800/2802/2C00/2C02 全部匹配。两条路由的 SCTLR.M 均为 0，仍有活跃路由引用，绝不可当作空闲。sCR0 00200406 必须维持未匹配拒绝。Wi-Fi 只允许精确 1C01→5，1C00 保持拒绝。
- 原生 HalpIommuRegisterBuiltinPlugins → ExtDiscoverSmmu 设置接口模式 1。无表、仅 QC CSRT、仅 IORT、两种 QC 声明及错误 CSRT 对照均未注册控制器。QC 标志为 1 时该入口跳过 IORT 解析。6 组内存实验均移除 MADT ITS，保留 MSI Frame，16/16 地址和数据生成成功。该实验未改发布版 ACPI。无控制器时零写入不证明接管成功。
- Stage 2.1 的反事实回放中，QC 扫描跳过现有 CBAR.type=1。SmmupV2EnableIommu+0xC8 在 Phase 3 的序号 2/5/6（从零计）清 SMR0/3/4。混合固件声明甚至在使能前将 S2CR0 改指 CB2。QC 模式 2、无父域的独立 S1 请求返回 C0000001。无需假定所有私有 OEM 路线都不可能，现有自动入口已经不满足零瞬断要求。
- hal.dll 的 76 个导出转发到内核。内核名含 IOMMU/SMMU 的导出仅 IoGetIommuInterface[Ex]。HalpGetIommuInterfaceEx 回放 v1/v2/v3 返回 120/192/232 字节，提供域、设备、映射、失效和通知等消费者操作。HalpExtRegisterResourceDescriptor+0x1E4..250 的实际分派只有定时器、DMA 通道、缓存、DMA 控制器，其他返回 C0000002。DMA 通道控制器不负责注册 SMMU。HalpIommuRegisterDispatchTable 属内部全局分派。qciommu.sys 与 qcsmmu8280.sys 导入 IoGetIommuInterface，不能据此认定它们是提供者。未发现公开、可为单 SID 注册 S1 控制器的扩展接口。WDK 28000 头文件只用于核对 ABI。

### 24 组新增策略回放

policy.py 定位字符串候选，logs/dmar-branches.log 与 preadd.log 核实指令，policy_cases.py 从 PiDmaGuardProcessPreAddDevice 跑到策略保存。注册表、设备对象、Verifier、外接判定、属性服务及 HAL 能力是模拟输入。下表为该版本观察到的策略输出，0 表示清除或无明确策略，1 表示不兼容，2 表示兼容。不要把输入的 DWORD 与输出枚举混用。

| 优先级 | 实际读取与判定 |
|---|---|
| 前置状态 | 没有设备 IOMMU 扩展时直接返回。扩展 +10h bit4 强制 1，随后检查 +11h bit1 或设备 +230h bit20 可强制 2。没有给这些内部标志猜测公开名称 |
| 设备级 | +68h 调 PipDmgGetDeviceDmarPolicy，设备键下 DMA Management 先读 RemappingFlags，再读 RemappingSupported。Flags 缺省为 0。Supported=0 得 1，=1 且 Flags.bit0=0 得 2。bit0=1 仅外接或符合 DMA Verifier 条件时得 2，否则为 0。这个 0 也阻止服务回退。其余位未参与此判断 |
| 服务级 | 设备查询失败、Supported 缺失或非 0/1 才由 +74h 调 PipDmgGetDriversDmarPolicy。读取各服务 Parameters 下的 DmaRemappingCompatible。缺失或非法忽略，0 否决，1/3 兼容，2 在 Verifier 下兼容，否则取决于是否外接。遍历六个链表，明确否决优先，其次条件项，再次兼容项。测试中 [1,0] 得 1，[1,2] 内接且无 Verifier 得 0 |
| 应用 | ATS 属性保存成功后 +F0h 调 PipDmgSaveDeviceDmarPolicy。仅策略 2 再查询 HAL 能力。两例均保存 DEVPKEY_Device_DmaRemappingPolicy=2，但 HAL 返回假时扩展 +10h bit0 为 0，返回真时为 1。即使为 1，也还需验证实际域、映射和撤销 |

原 INF 的 [QcWlan.Service.AddReg] 第 304 行仅设服务级 DmaRemappingCompatible=1。该声明无法建立 CB5、选择 S1 或保证设备实际使用 IOVA。设备键和其他驱动会改变结果。详见 logs/policy-cases.log、dmar-prestart.log、hal-interfaces.log。

## 2. qcwlan8280.sys 与 helper 的衔接

本地 1.0.4369.8700，SHA-256 为 aa48b6d60275c041711f06ad59ab921eb605e6d004fc1d079f9613c396458cbe。INF 第 33 行匹配 SUBSYS_010817CB，KMDF 1.33，MSISupported=1、MessageNumberLimit=16。

- logs/irq.log 的 15 个用例中，单条常规 MSI 原始描述符，8 或 16 消息通过资源处理和模拟 D0，MHI/CE/DP 分别为 2/1/5 或 2/9/5。少消息、无 IRQ、INTx、多个独立 MSI-X 描述符走请求 8 的重启路径，12/32 消息也未通过。此前真机 K60MsiProbe 已见 BAR0 63E00000 长 2 MiB、MME 16、地址 17110040、数据 0320。只证明分配及编程，未证明 ISR 到达。
- logs/dma.log 的 13 组用例中，RVA 34298 首建 ScatterGather Profile 2，最大传输 8 MiB，DMA v3，单次传输标志。343B4 从首个对象取得 WDM 适配器。条件开启后 34484 再建 ScatterGather64 Profile 4，覆盖宽度 36 位。DmaAddressWidth 元数据默认 36、范围 32–39，独立开关 enableDMAEnaler36 原名如此，表中默认 0。**已证实有 36 位配置路径，未证实真机所有缓冲都走 36 位。** 32 位 MSI 地址也不能推导 DMA 宽度。
- 8440 分配例程使用 DMA_OPERATIONS+110h 的 AllocateCommonBufferWithBounds，最低逻辑地址 02000000，回放将 41000000 传回调用方及元数据。元数据失败时调用 FreeCommonBuffer。另一路以 FFFFFFFF 为上限分配连续内存并经 MmGetPhysicalAddress 返回 85000000。后一路是强制条件对照，初始化路径 2E790 和 2E9B0 将 dmaV3AllocApi 对应标志设为 1，未见分配失败自动切换为物理地址。140 个直接导入里无直接 NDIS SG 分配或 IOMMU 注册。WDF 函数表和适配器间接调用仍需追踪。logs/driver.log 的静态候选 90880、10E0D4、1729E8 为地址计算误命中，见 logs/evidence.log。
- 接口边界应放在能拿到真实分配、锁页 MDL、每个 SG 段、设备逻辑地址、方向和完成通知的一方。普通过滤器即使能参与 BUS_INTERFACE_STANDARD.GetDmaAdapter 查询，也不能保证所有缓存适配器、框架队列及直接 PA 路径经过它。原包可继续用的前提是证明全覆盖并有受支持的衔接点。否则需要厂商 DMA 提供者或能配合 helper 的 WLAN 驱动。预留一块低内存不会自动改变闭源驱动的分配策略。

## 3. MBI 页与 RC0 路径

本地 Arm GIC-600 TRM 表 4-20（gic600.txt 6354–6379）及 IHI0069.txt §4.5、§8.9.1、§8.9.19。按参考 GICA 别名布局分析，不把 MBIS=1 等同于已逐寄存器确认 SM8475 实现。

| 17110000 起的页内偏移 | 属性与边界 |
|---|---|
| 000–03C、044、04C、054、05C–FFC | 保留，共 1020 个 DWORD，不读写探测 |
| 040 | SETSPI_NSR，WO。向获准的有效 SPI 添加 pending，传统编号字段 [9:0] |
| 048 | CLRSPI_NSR，WO。可影响获准 SPI 的 pending，不能保证只清自己产生的事件 |
| 050、058 | 可选 Secure SET/CLR，仅安全访问，不可据此推断 NS 可用 |

SET/CLR 受安全属性、NSACR 和中断状态限制。边沿与电平的清除语义不同，电平源的 CLRSPI 与 ICPENDR 不一定互相替代。不能承诺写后恢复现场。4 KiB S1 页能避开主 GICD 17100000、旧 ITS 页 17150000 和 GICR 17180000，但无法限制为单独的 +40、特定写宽度或数据 320–32F。MADT 只分配 800–815，没有形成硬件白名单。即使只开放 +40，也还需限制消息数据。不得将此整页按普通可写 DMA 内存交给端点。

**RC0 最合理的默认假设是普通上行写按 RID 0100 → SID 1C01 → CB5 处理，MSI 是否另行截获仍未证实。** Wifi.c:232–241 设置 BDF 到 SID 并清旁路位，不能证明每类 MSI 写都经过同一通路。Identity.h:9、201 仅映射 scratch 和旧 ITS 页。若请求到达当前 CB5，17110040 应翻译失败。Phase2.h:99、249 的隐藏桥 CMD=0002，端点被 Windows 开到 0406 也不证明桥已转发。原厂 mondrian-stock.dts:18273、18298、18339–45 同时描述 ITS、IOMMU 和禁用的 qcom,pci-msi 别名，SPI 768–799 加 32 得 INTID 800–831。Linux 的 DWC 内部接收器是另一条路径。以上均不能证明 Windows 的端点消息会旁路。

**需要新增真机路径证据，不建议 CPU 写一次门铃。** 先争取已有硬件跟踪或厂商路由文档。若仍无结论，单次受控端点事件才有辨别力。须事先具备唯一归属、已连接的向量、端点可控且不发其他 DMA、受控桥转发、可恢复的局部故障处理和独立观测。维持 MBI 未映射，排除其他映射和其他触发源。若同步捕获 SID 1C01、CB5、FAR 17110040 的写翻译故障，支持该次经 CB5。若唯一端点事件触发预期 ISR，且证实页表、TLB 和所有替代映射都排除，则支持另有投递路径，仍需查其过滤能力。两者皆无不能判定，可能在桥或中断链上被拦截。单看一个 pending 位、BME、无故障或 CPU 写入均不够。当前不满足主动试验前提。

## 4. 还需跨过五道门槛

1. **先离线验证 DMA 契约。** 在原驱动的申请、实际描述符提交、完成和释放处核对不同 IOVA/PA、高 PA、SG、多队列、失败和复位。能否让原包协作在这一步决定。无法全覆盖就转厂商接口或适配驱动。
2. **实现并验证单域所有权。** 先用自有测试客户端，交接前核实全部 SMR/S2CR 高位、CB5 独占、ASID 与电源管理所有者。固定槽号只作检查，归属变化立即停止。保留 SMR4，优先用 32 位低 IOVA 映到经验证的 36 位 PA，按需另验宽 IOVA。专用独占页、最小权限、缓存同步、撤销和局部 TLBI 完成后才回收。不写全局控制、其他槽/CB，拒绝全 RAM 映射。
3. **独立验证 MSI 路径和隔离。** 查明桥 BME 和实际路由。经 CB5 时还需硬件消息过滤或受支持代理，旁路时也须证明源、地址和数据限制。无法约束时停止。最终以端点真实 16 路或 8 路 ISR/DPC 为准。
4. **验证电源与错误恢复。** 在安全域和中断处理就绪后才允许上行，检查启动、取消、D3/D0、复位、退出、故障恢复，确保先停 DMA、排空再拆映射。启动盘和显示零瞬时变化。不得依靠驱动退出后再修复。
5. **最后验证 WLAN。** 确认资源后才考虑 qcwlan，验证 MHI、QMI、固件、M11A 对应 BDF/校准和地区参数、NDIS 扫描、关联、流量与反复设备电源切换（保持系统休眠关闭）。五项是验收条件，不是承诺五次构建即可联网。

## 证据与复核

本轮续接未重跑已有重任务。新跑 policy.py、policy_cases.py 和 evidence.py，保存静态调用链与断言。policy.py 的邻近 ADRP 搜索有重复候选，分支结论以反汇编和 24 组测试为准。logs 内的静态指令与数值是本地分析记录。公开版校验与外部输入约定见 [复现说明](../README.md)。所有表只作内存实验，禁止直接发布。没有生成或修改固件、安装驱动或接触设备。
