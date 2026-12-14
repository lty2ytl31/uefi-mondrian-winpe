# Adreno 730 上电和首次写回

适用范围为 16 GB Redmi K60（mondrian、SM8475、Adreno 730v3）和原版 BYDJ PE
V4.0.3 ARM64。版本 0.3.0.0 的 KMDF 驱动已在电脑上用模拟硬件跑通[固定首帧](RENDER.md)。
没有让真机上电。当前实机固件缺少所需资源。即使换成候选 ACPI 表，
还需要 Windows 板级服务提供者。仓库实现了服务接口的使用方和离线测试模型。

## 启动流程

1. `install/driver.c` 第 36–151 行匹配完整硬件 ID，准备 GMU 镜像及 HFI 队列，
   校验 OEM7。要进入上电路径，原始及转换后的资源都须匹配独占的 7 段内存和
   3 个电平中断。只从原始描述取 GSI 332、336、337。拒绝额外范围、共享资源或
   用更大的范围覆盖多个窗口。只用到其中 5 段，未访问独立 AO 和 CX 调试窗口。
2. `install/driver.c` 第 153–224 行管理 D0 生命周期。电源管理队列只接收
   80 字节状态和 2336 字节首帧的只读查询。用户态不能提交命令、地址、供电值或授权。
   `install/board.c` 第 123–185 行向同一设备栈请求版本 1 的 `K60_BOARD_V1`。
   先取得独占权，再核对芯片型号和共享窗口。该接口由本项目定义。
3. `kmd/first/windows.c` 第 169–308 行复用 WDK 初始化路径。KMDF 使用
   `MmMapIoSpaceEx` 映射已核准的转换后地址，WDDM 库保留 Dxgkrnl 回调。
   第二次读取 OEM7 时逐字节比较准备阶段的副本。还需检查固定微码摘要、
   PAS13、连续非缓存分配、路由槽和物理地址范围。任何失败都早于父电源写入。
4. `kmd/first/power_table.c` 第 13–36 行和 `rails.c` 第 65–211 行根据 GMU
   500 MHz 表项选取 MX、CX 的 ARC 索引。不得降低其他客户的聚合下限、
   超过提供者给出的上限或改写 GPLL0。只使用 APSS DRV2 活动 TCS3，
   检查 TCS4 冲突。清旧事件后，观察本次忙闲转换、两条新命令的进展或新完成位，
   要求两条命令均已发出并完成，且通道空闲，才开启 CFG AHB。拒绝用旧状态通过。
5. `kmd/first/engine.c` 第 86–284 行和 `internal.h` 第 67–91 行检查 CX 时钟、
   冷态 GX、CM3 复位和中断状态，建立两套独立 SMMU 映射。采用屏蔽中断并轮询的
   方式检测看门狗、AHB、围栏及 CM3 故障。核对 GMU 启动和 HFI 应答
   `4 → 3 → 14 → 30 → OOB → 10`，再检查 GX 电源和时钟均已开启。
6. 由[首次提交代码](FIRST-SUBMIT.md)发出固定命令、请求 PAS13 认证并校验写回。
   读写指针、独立标记、完成序号及最终页表都须正确。新增一次固定 R2D 命令提交，
   核对 576 个像素和保护区后释放 GPU 的 OOB 请求。没有向应用开放队列或接管显示。

## 板级接口与恢复

`install/owner.h` 定义 ARM64 的 72 字节接口和 176 字节授权数据。
`acquire` 必须交付全新冷启动代次、真实独占权、六个路由槽、GMU 上下文、
ASID 1 和 2、启动带宽、已映射的 DRV2 与 GCC、有效的供电上下限、
真实 SCM 调用及独占 ZAP 保留区。它还必须负责中断、全局 SMMU 策略和
同一电源控制器上的其他客户。仅有设备 ID、OEM7 或静态地址不足以取得这些权限。
未找到能提供这一组能力的 K60 Windows 实现。当前只有测试代码模拟该接口。

`live` 必须能快速判断授权是否仍然有效。失效后不能访问设备或继续报告成功。
首次尝试写入供电寄存器后，任何失败和 D0 退出都要求调用提供者的 `recover`，
由它复位设备和 PAS、撤销路由、排空 DMA、恢复聚合投票与时钟。
`install/board.c` 第 94–119 行还会检查 `stopped`，确认后逆序解除映射、
清空并释放缓冲区、归还授权和接口引用。若复位失败，驱动保留资源并报错。
如果板级服务始终无法确认停止，资源会一直占用，可能需要重启。
不会自动重复上电。实机仍需验证驱动签名、连续内存分配、供电、认证和恢复。

## 结果判读

| 环境 | 预期行为 |
| --- | --- |
| 现用固件模板，3 段内存和 1 个中断 | 报告缺项 `0x5F8`，不申请板级服务 |
| 完整资源，OEM7 无效 | 报告供电表异常，不映射 GPU |
| 完整资源和合成 OEM7，没有提供者 | 报告缺少板级服务，零次寄存器写入 |
| 模拟提供者和外设，正常路径 | 供电步骤 11、核心阶段 16、5 次 HFI 应答、3 次模拟 PAS 调用、首帧回读通过 |
| 复位或 DMA 停止无法确认 | 禁止返回先前的成功状态，保留资源 |

[独立构建和复测](PE-SETUP.md#构建和复查)会执行 ARM64 机器码，检查生成的页表、
命令包和安装器资源。模拟器替代了 WDF、板级服务、寄存器、时间、认证和 GPU。
它没有执行 GMU 或 SQE 微码。结果无法证明实机上电，也无法证明图形加速。

## 对照资料

- [K60 原厂设备树](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L5312-L5321)
  第 719–725、769–772、5312–5321、17282–17301、17560–17804 行。
  [RPMh 控制器](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/drivers/soc/qcom/rpmh-rsc.c#L157)
  第 41–46、72–93、157–194、394–404、998–1006、1088–1097 行。
- [SM8475 参考](https://github.com/mzyxsl/UniXNU-mondrian/tree/76552b88441757defce4080a241c2f0ea7464538/drivers/PongAdreno)
  的 `PongAdrenoPlatform.cpp` 第 92–181、332–378 行和
  `PongAdrenoClocks.c` 第 40–55、103–155 行。此处按板级聚合下限投票。
  同 SoC 的 UniXNU-pong `ffdad78` 中检查了 `board.toml`、`userland/README.md`
  第 23、70、94 行、脚本和迁移记录，未找到 Windows 供电服务。
- [高通 KGSL 的 GMU 实现](https://github.com/qualcomm-linux/kgsl/blob/9ae39989ab1fe8e2bbcbd5245a0dc1e353e72473/adreno_gen7_gmu.c#L618-L674)
  第 618–674、739–749、1497–1529、1594–1675、2294–2355 行。
  同一提交的 `kgsl_gmu_core.h` 第 132–140 行、`adreno_hfi.h` 第 42–48 行和
  `adreno_gen7_hfi.c` 第 795–816 行给出错误位与应答处理。
- WDK 1.15 `wdffdo.h` 第 448–491 行和 `wdffuncenum.h` 第 156 行。
  微软的[驱动自定义接口](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/using-driver-defined-interfaces)、
  [D0 退出](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdfdevice/nc-wdfdevice-evt_wdf_device_d0_exit)
  和[内存映射](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-mmmapiospaceex)。
