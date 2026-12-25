# Elish 源码核验与 K60 移植边界

**结论：Elish 公开的 Wi-Fi 代码在 UEFI 为端点建立旁路。Windows PEP 可确认负责 WLAN 供电，公开的 Windows S1 页表实现服务于独立 Adreno SMMU。没有找到 Windows 为 QCA6390 建立有界 APPS S1 域的源码证据。**

据此修正 Stage 2.2 的类比。K60 可以参考 Elish 的职责拆分和 GPU 页表设计，但“仅管理 Wi-Fi CB5 的 Windows helper”仍是 K60 待验证的独立方案。Elish 跑通 Wi-Fi 不能证明该方案已成功，也不能证明原版 qcwlan8280 能透明接入它。

## 一、证据范围

本地只读审阅 WOA-AT-ELISH，浅克隆 [ba8a7471db8d8bd19f4963526195866fa24da658](https://github.com/sjkxciuciu/WOA-AT-ELISH/tree/ba8a7471db8d8bd19f4963526195866fa24da658)，337 个跟踪文件，其中 uefi/ 下 18 个。以下行号均指此提交。未运行仓库脚本或设备操作，没有核验发布二进制或其他仓库。

README.md:46 将 02_elish-pwr、03_WLAN_QCA6390、供电和 PCIe0 SMMU 并列；103–106 说明 UEFI 只提供新增文件。两个包名在这个快照中仅见于中英文 README。缺完整 KernelErrataPatcher 调用方、所引用的 AML/ASL 和可与发布包逐字比对的驱动。下文区分源码可达路径和实际发布状态。

## 二、UEFI 的真实写入链

主要依据 [ElishPcie.h](https://github.com/sjkxciuciu/WOA-AT-ELISH/blob/ba8a7471db8d8bd19f4963526195866fa24da658/uefi/edk2-msm/Platform/RenegadePkg/Drivers/KernelErrataPatcher/ElishPcie.h#L347-L445)，位于 uefi/edk2-msm/Platform/RenegadePkg/Drivers/KernelErrataPatcher/。

1. **链路与总线。** 第 9–15、22–27、507–605 行。假定共享 PHY 电源已开，控制 WLAN_EN、PERST、GDSC、时钟、复位、PARF、QMP PHY 和 LTSSM。关键时钟未开则退出。链路建立后写 DBI+18h=00010100，DBI+04h OR 6 开根桥 MSE 和 BME，设置 60100000–601FFFFF 的 CFG0，检查 17CB:1101。顺序上，开桥 BME 早于随后配置 SID 和 SMMU。K60 端点是 17CB:1103。
2. **ECAM。** 第 255–292、607–609 行。源码预期 MCFG 60000000、总线 0–1；修正桥类、关闭 L0s、用 DBI2 关闭根口 BAR0/1，两个 PARF blocker 分别覆盖每条总线偏移 1000h–FFFFFh。这里没有 K60 的 iATU 迁移和 32 KiB CFG0 窗口。第 618–656 行的 63F00000 端点 BAR、两端 BME、显式 MEM iATU 是独立诊断函数，不能当作每次正常启动都会执行。
3. **区分两张表。** 第 447–504 行按大端 BDF 做 CRC8，多项式 07。清零的是 RC0 自己的 256 项 PARF BDF→SID 表（+2000h），并非 APPS SMMU 的全部 SMR。RID 0000/0100 分别使用 SID 基数 1C00 加偏移 0/1。端点索引 15h，值 01000100。注释把早期 BHI 取固件失败归因于未配置这张表。此处没看到 K60 Wifi.c:241 的 PARF+2C00 显式清旁路位，不能据此删除 K60 的操作。
4. **APPS SMMU 盘点。** 第 236–240、294–345 行。基址 15000000，读取 sCR0、IDR0、IDR1，扫描 min(NUMSMRG,128)，按 VALID、SID 和 MASK 检查根与端点。没有写 sCR0，也没有全局清槽。根 1C00 不新增匹配，也未强制删除已有根路由。端点已有任意覆盖匹配时返回 E1，不核实既有域是否安全、是否足够。
5. **端点旁路。** 第 347–445、607–615 行。ELISH_PCIE_SMMU_BYPASS=1。选首个 VALID=0 的槽，保存旧 SMR/S2CR。两条路径均在配置完 S2CR 后才发布 SMR=80001C01（精确匹配，无掩码）。

| 路径 | 实际操作 | 对端点的含义 |
|---|---|---|
| BypMode 1 | 写 S2CR=00010000，检查 TYPE=1 | 直接 BYPASS，不走 CB 页表 |
| BypMode 2 | 若直接旁路不被接受，按 IDR1 计算 GR1/CB，倒序找无有效 TRANS 引用的 CB。写 SCTLR=0、CBAR=00010000、S2CR=CB 号（TYPE=0） | CBAR.TYPE=1 选 S1 上下文、S2 旁路，但 M=0 关闭 S1 翻译。意图是模拟旁路，没有建立受限页表 |

两条路径都没有为 Wi-Fi 写 TTBR、TCR、MAIR 或页表，也没有配置真正的 S2 翻译。不能仅凭 TYPE=TRANS 判断 DMA 已受限。直接旁路与后备路径究竟哪条在发布机器上生效，需要 BypMode、BypSmr、BypS2cr 和实际 CB 寄存器，不能从源码默认值认定。旁路只描述该 SMMU 层，其他总线或安全域仍可能拦截。

**故障边界。** 第 399–443 行只按可见有效路由排除已用 CB，另有限定 1 MiB 范围；没有验证 UFS/显示可见性、CB 其他占用者或最终 SCTLR 读回。回读不符时尝试恢复旧值，但没有恢复后逐项验证。第 615 行仍会把总 Result 设为 0，BypMode 的错误独立保留。若 SMR 静默读零而写生效，照搬可能先改 K60 槽 0 的 S2CR，后备路径还可能选中 CB74。正常可见的 K60 已有 1C01，原函数会提前退出，无法解决 DMA4K 限制。

**ACPI 与调用证据。** [elish.fdf.inc:24–45](https://github.com/sjkxciuciu/WOA-AT-ELISH/blob/ba8a7471db8d8bd19f4963526195866fa24da658/uefi/edk2-msm/Platform/Xiaomi/sm8250/elish.fdf.inc#L24-L45) 引用 KernelErrataPatcher，列出 DSDT、MADT、FACP、GTDT、BGRT、MCFG、PPTT，未列 IORT/CSRT。注释称补 PPTT 后解决 NDIS 初始化问题。可见调用点为 Platform/RenegadePkg/Library/PlatformBootManagerLib/ElishUsbImages.h:778–827 与 uefi/gpuv13/ElishUsbImages.h:1002 的诊断分支。注释提到 ExitBootServices，但缺普通启动调用方。因此只能确认该片段的打包意图，不能确认运行时无动态表、实际 _CRS、MSI 路径或最终 EBS 执行顺序。

## 三、Windows 驱动逐项核验

| 模块与源码行 | 确认的动作 | 作用范围 |
|---|---|---|
| [pep/src/pep.c:274–385](https://github.com/sjkxciuciu/WOA-AT-ELISH/blob/ba8a7471db8d8bd19f4963526195866fa24da658/pep/src/pep.c#L274-L385)、59、872–917 | WLAN 投票开关为 1。EvtDeviceAdd 在日志缓冲就绪条件下调用 VoteWlanRails，经 APPS RSC DRV2 18220000 的 TCS0 请求 smpa4/6、smpc8、smpa5 的电压、使能、HPM。检查空闲并轮询完成 | 写 RPMh 供电寄存器。未见在此操作 APPS SMR4/CB5，也未见 WLAN DMA 分配接管 |
| pep/src/pep.c:52、92、667–801、855–865；pep/build.ps1:34 | 早期 WriteTestSmr 诊断由 ELISH_SMMU_PROBE=0 关闭。另有独立 GmuRunOnce 路径 | 关闭诊断不等于 GPU 不写 SMMU。GPU 基址 03DA0000，区别于 APPS 15000000 |
| pep/src/ 与 gpu-kmd/ 的 gpu_smmu.c、gpu_smmu.h | 两份 C 逐字节一致，两份头也一致。gmu_run.c:382–410 用 CB0、SID 5、MASK 400h。gpu_cp.c:32–33、635–652 用 CB1、SID 0、MASK 401h | 均为独立 Adreno MMU1 的本地编号，不能解释成 APPS 的 UFS/显示槽 |
| [gpu_smmu.c:150–274](https://github.com/sjkxciuciu/WOA-AT-ELISH/blob/ba8a7471db8d8bd19f4963526195866fa24da658/gpu-kmd/gpu_smmu.c#L150-L274)、317–343、440–447 | 逐页建表，找首个无效 SMR，配置 CBAR.TYPE=1、CBA2R.VA64、TTBR0、TCR/TCR2、MAIR、局部 TLB 失效与同步，SCTLR.M=1 后发布 S2CR/SMR。另有故障停顿和局部清理 | 真正启用 S1。sCR0 见读取，未见全局写。初始 PA 32 位。清理会清本槽和关闭本 CB，不是恢复任意旧上下文 |
| gpu-kmd/gpu_boot.c:708–731；[elishgpu.c:606–622](https://github.com/sjkxciuciu/WOA-AT-ELISH/blob/ba8a7471db8d8bd19f4963526195866fa24da658/gpu-kmd/elishgpu.c#L606-L622)、384、548–551、1426–1430 | KMD 有自己的 GPU 启动路径。按 GPU 空闲前提将 CB1 TCR2.PASIZE 从 0 改为 1，扩至 36 位输出并执行 TLBIALL/TLBSYNC | 可借鉴低 IOVA 配高 PA 的思路。此处没有为 WLAN 暴露 WDF/NDIS 映射接口 |
| backlight/elishbl.c:91–92、244、393–456、548–561 | 额外发现 APPS SMMU 诊断。步骤 8/9 读取，步骤 10 可给另一个 SID 0 写空槽 S2CR BYPASS 和 SMR VALID | 受 ELISH_USB_DIAG 编译条件保护，注释标明发布版关闭。不能当作正常 PEP 行为，也不能说仓库绝无其他 APPS 写入代码 |

**全局状态结论。** 在已审阅的 Elish Wi-Fi 和 Windows 源码中未见 APPS sCR0 全局改写、批量清 SMR 或 Windows PEP 接管 PCIe0 S1 页表。未公开的组件不在该结论范围内。GPU 的全局空间寄存器和槽有局部写入，属于另一台 SMMU。GPU 代码轮询超时后仍可继续，部分读回只写日志，不能直接用于 K60 共享控制器。

## 四、K60 决策

**区分 S2 能力与旁路策略。** 本快照没有足以证明 Elish APPS S2TS 的实测 IDR0。即便按 SM8250 有 S2 的前提分析，上述两条 Wi-Fi 路径都没有使用 S2 页表。K60 的 S1-only 不排斥 CBAR.TYPE=1。关键是 SCTLR.M=1、正确的 S1 页表和最小授权。K60 实测同为 TYPE=1 的 UFS/显示 M=0 仍有所有者，Wi-Fi CB5 的 SCTLR=27h 则 M=1。既不能把前者视为空闲，也不能把后者改成 M=0 来换取连通。

| 可借鉴 | K60 必须保留或重新实现 |
|---|---|
| 供电、链路、枚举、RID/SID、DMA 分层验证，关键时钟检查，匹配前先验证掩码 | 保持双容量 MSI16-461G、BUS1、现有 32 KiB CFG0、iATU 迁移、MADT MSI16、无共享 SMMU IORT/CSRT。不可套用 Elish 的桥拓扑、BAR、引脚、TCS0 或电压 |
| 精确匹配端点，读回 CRC8 表项。K60 已实现同一索引和值 | 不全清正在使用的 PARF 表。1C00 持续拒绝。不得复制 Elish 先开根桥 BME 的顺序，不凭 Result=0 交接 |
| GPU 的页粒度映射、独立 CB、局部失效和 36 位 PA 验证思路 | 仅在确认所有权后使用 SMR4/CB5，保护 00E0→CB74、2800/0402→CB3 和全部其他流。保留未匹配拒绝、读零防护、超时停机、回滚读回及脏状态交接阻断。禁止直接旁路、M=0、全 RAM 映射或全局控制改写 |

**建议下一步只做离线 DMA 生命周期验证。** 追踪 qcwlan8280 的 CommonBuffer、SG、物理地址路径、提交、完成和撤销，证明实际设备地址与被授权页一一对应。同步查清 MSI 是否经过 CB5，以及是否能限制到 17110040 和授权 INTID。Elish 旁路成功不能解决 K60 的门铃隔离。在这两项成立之前，不开隐藏桥 BME，不开放整个 MBI 页，不加载 WLAN。若能取得 Elish 发布版的正常启动调用方、ACPI 转储、BypMode 读回及 02_elish-pwr 的文件清单，才能补足源码与实机之间的证据缺口。
