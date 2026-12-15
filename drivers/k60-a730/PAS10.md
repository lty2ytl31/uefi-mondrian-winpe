# K60 Adreno 730 Windows ARM64 0.4.0.10

本地测试签名的开发包。配套 K60-SCM 固件配置及触摸驱动 0.1.0.3。
不含固件、触摸驱动或 PE。K60-Screen 沿用 0.4.0.9 的诊断 ABI。
Update-CX.cmd 仅供后续获准的 PE 测试，本轮未运行。此包未验证 Windows
实际加载、TrustZone 调用、物理总线或屏幕输出。

## Windows 接管范围

K60Board.sys 的原生路径仍要求 OEM7、唯一有效的 K9GP、九段 MMIO、
三个独占 IRQ 和配套触摸资源。当前候选固件缺少可信的上游所有者，
正常启动退回七段资源。单独更换驱动不能启用原生首帧。

- 在注册中断前使用原子操作和 ZwCreateKey 申请易失键
  HKLM\SYSTEM\CurrentControlSet\Control\K60Pas13Consumed。
  仅当新建成功且句柄关闭成功时准入。键不存放授权，创建失败或
  已存在只会拒绝。直到 SYSTEM 配置单元卸载才清除。即使设备启动
  中途失败，也不支持在同一次启动里反复卸载重装或重新枚举后重试。
  不要删除标记来强制重试。未验证 WinPE 实际注册表权限和重启行为。
- D0 接管时重新检查 CM3、GX、GBIF、三路中断及 SCM 的五个 PIL
  接口和 PAS13 支持。传输层保留 x6 续调，拒绝不明确的完成状态。
  原子门覆盖接管、元数据发布、认证、恢复和释放。并发请求返回失败。
  Windows 端只协调参与此协议的驱动，不能限制其他内核、EL2 或 TZ。
- 回收要求客户端停止与 AXI 仲裁停止分别得到回执。保持复位、
  停止双 TBU、读取两组空位图，阻断六路流、禁用两个上下文并
  同步 TLB，再次检查路由及两路新快照。晚到事务、旧有效位、
  停止位丢失或仲裁恢复都会阻止 DMA 回收。快照不能单独证明所有
  下游写入已经进入内存，仍需固件对平台完成条件的保证。
- 旧七段资源诊断和外部父驱动路径不颁发原生票据。此版本没有
  新增允许用户直接访问 SMC、物理地址或清除占用标志的 IOCTL。

## 参考和验证

LineageOS android_kernel_xiaomi_sm8450 提交 490755fcc6ccddb2fe73e66d3d76af0eda226372。
drivers/gpu/msm/kgsl_util.c 第 85–180 行，adreno_gen7_gmu.c 第 2567–2586 行，
drivers/firmware/qcom_scm-smc.c 第 172–198 行，qcom_scm.c 第 724–744 行。
Windows 易失键依据 Microsoft Learn 的 ZwCreateKey 说明。
本项目两次采样与本次启动拒绝重放是额外的保守检查。

测试使用 install/test_driver.py、test_platform.py、test_power.py、
test_ib.py 和 test_native.py。scripts/test-winpe-ddr16.py 对固件执行 ARM64
BDS 模拟，将其生成的测试表交给 test_native.py 的第二个参数。仅测试时
提供模拟所有者、SMC、WDF、易失键、GPU 以及总线响应。交付包不含测试表。
