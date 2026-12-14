# Adreno 730v3 缓冲区与间接命令提交

2026-12-14 · 0.4.0.0 · Windows ARM64 · GPL-2.0-only

## 适用范围

`K60-IB-ARM64.exe` 通过同目录的 `vulkan_freedreno.dll` 录制和提交 A7xx
二维命令。它使用专用的 KMDF 设备接口，返回线性 RGBA8 像素。当前接口可以清屏和
绘制有重叠的实色矩形。还没有为通用 Vulkan 应用实现 `vkQueueSubmit`、任意
着色器、显示呈现或 WDDM 调度。Direct3D 兼容层也需要完整 Vulkan 设备。

实机当前固件缺少完整 GPU 资源、OEM7 和 Windows 板级服务。只有测试夹具提供
这些条件。所有结果都是电脑端离线验证，尚无手机端上电、性能或可用性结论。

## 运行边界

- `install/owner.h` 更新为 v2，独占提供者必须验证并交出真实的 PAS13 预留区和
  command DB 范围。驱动检查地址宽度、对齐和物理别名。对已固定哈希的 ZAP
  适配层只更改地址来源，保留固件布局、签名、SCM 和所有权校验。v1 会被拒绝。
- `K60EncodeR2D` 调用 Mesa 真实的设置、颜色、坐标、目标布局发射函数，再录入
  BLIT 和 WFI。`K60SubmitPM4` 发送一份不含指针的请求。每次请求独占一个短生命
  周期的上下文。先完整覆盖图像，最多 48 次填充，尺寸上限 128×128。
  不接受任意寄存器、嵌套 IB、用户提供的地址或同步写入。驱动对全部字和
  未使用的尾部做检查，解析后仅修补目标 IOVA。
- `kmd/first/ib.inc` 按需分配不可缓存的命令、图像、栅栏和页表 BO。图像与
  栅栏不可执行，命令只读。仅保留固件启动映射和本次任务所需的私有映射。
  `smmu.c` 审计影子根，确认电源、路由、空闲条件后，在租用的 CB0 上切换
  TTBR0，执行 ASID 失效和同步，核对回读。GMU 维持原域。任务串行，共用
  已租用 ASID，各自使用新的翻译根。当前不支持进程间并发和跨请求保留 BO。
- 栅栏和读指针完成后切回原根，再检查每个像素与保护区、清零并释放。
  切换结果不明确或 DMA 故障时保留所有相关页，等待板级复位并确认总线静止。
  首帧自检仍在独立的启动 scratch 上运行。后续提交使用动态缓冲。
  当前每次上电使用一个 8192 字环，首帧后允许 635 次 12 字提交，拒绝跨末尾覆盖。
- WDDM 静态库的二值等待使用每个等待者独立的内核事件。持锁检查并登记，
  解锁睡眠，唤醒时重新验证句柄和状态。相对等待最长 50 ms，保留绝对期限及
  零超时查询。该路径与 KMDF 同步提交分开验证。

## 复查

按 [构建说明](RENDER.md#离线复查) 构建 Turnip 和安装器。在相同工作目录执行

```bash
python3 -B "$d/install/test_ib.py" "$p"
python3 -B "$d/tests/session.py" "$p/bringup" "$p/artifacts/vulkan_freedreno.dll"
STRICT_PM4=1 bash "$d/render/verify.sh" "$p" "$p/artifacts/vulkan_freedreno.dll"
```

两个 ARM64 模拟环境连接真实 DLL 与签名 SYS。系统服务、CP 执行和设备均为模型。
实际测试包含 5 次提交、17 个非法请求、内存不足、物理别名、坏像素、保护区破坏、
SMMU 故障、超时、陈旧栅栏与 TLB 同步故障。检查重试拒绝及复位后的资源回收。
旧的 50 组初始化、14 组设备、74 组供电和 30 组安装器场景继续通过。
120 ms 待测试例只进入三次阻塞等待。测试还执行了等待期间的真实 ARM64 完成回调。
完整 Vulkan API 的像素对照由电脑端 lavapipe 完成。

## 依据

- Mesa 3b45ed48 [PM4 定义](https://github.com/chaotic-cx/mesa-mirror/blob/3b45ed48e81f5237e66199add1d4aaa25150e270/src/freedreno/registers/adreno/adreno_pm4.xml#L268-L276)，
  [R2D](https://github.com/chaotic-cx/mesa-mirror/blob/3b45ed48e81f5237e66199add1d4aaa25150e270/src/freedreno/vulkan/tu_clear_blit.cc#L656-L766)
  第 287–305、427–501、656–766、797–821 行。
- 见 [输入校验表](kmd/first/inputs.py)。UniXNU-mondrian 的
  `ArmSmmu4KContext.c` 第 50–87 行、`ArmSmmu4KProgram.c` 第 26–43、146–195 行。
  同 SoC 的 UniXNU-pong 板级配置、用户态、构建及迁移笔记没有找到 Windows 实现。
- 微软 [KeWaitForSingleObject](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kewaitforsingleobject)
  的相对时限和 KernelMode 栈驻留要求，以及
  [KeSetEvent](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kesetevent) 的唤醒规则。
