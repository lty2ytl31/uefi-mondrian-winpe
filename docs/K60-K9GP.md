# K60 UEFI 与 0.4.0.9 的 GPU 交接

本配置在八核 DDR16、WinPE USB、UEFI UFS、单卷 userdata、
A730 资源和触摸配置基础上增加 `-D MONDRIAN_K9GP=1`。
产物在 Build/mondrianScmPkg。旧配置保持独立。授权路径需要配套的 0.1.0.3 触摸驱动。

## 授权边界

当前 SEC 没有受信的 GPU 独占服务，正常启动时不会发放授权。
没有找到能在 K60 上完成全部保证的先行实现。UniXNU-pong 的
userland/README.md 第 23、70、94 行也没有提供这种板级服务。
不要把测试 HOB、票据或测试表放进固件。没有实际发放者时，
使用这份镜像无法启动 0.4.0.9 的原生首帧。

受信的早期板级所有者必须先落实 drivers/k60-a730/CX-PROBE.md
第 163–175 行的九项条件，包括 PAS13、EL1 SMC、全局故障管理、
复位保持、互连排空和冷启动有效期。由它为当次启动生成票据，
在进入 DXE 前用 gMondrianGpuLeaseHobGuid 提交唯一一份
MondrianGpuLease.h 定义的 48 字节小端数据。此私有接口信任整个
早期固件和 HOB 链。GUID、校验和及非零票据都不能认证不可信输入，
也没有跨启动的防重放能力。禁止从 DT、磁盘、变量或用户态导入。

触摸驱动 driver.c 第 195–205 行在 GT9916 识别失败时会发起供电投票。
drivers/k60-touch/power.c 第 24–35 行和 GPU kmd/first/rails.c
第 8、95–121 行使用同一个 APSS DRV2 TCS3。所有者必须持续供电、
保证两方访问互斥，并绑定 OEM8 的 ldoc2 电源地址。仅检查空闲位
无法满足条件。TouchPolicy 的两位由所有者声明，UEFI 不提供仲裁器。
授权时，WinPeTouchLease.asl 通过同一 K9OK 选择器取消触摸的 DRV2 窗口。
触摸 0.1.0.3 要求两个 GPIO 窗口与唯一 K9GP 同时出现。面板未供电时
返回诊断状态，禁止尝试 TCS3。无授权时恢复旧的三个窗口和 OEM8 投票。
旧触摸驱动在两窗口模式下会拒绝启动。该机制只约束这两个配套驱动，
无法隔离其他特权软件。

## 在线所有权检查

本分支要求私有协议第 2 版。详见[固件及 LineageOS 证据](K60-SCM-REVIEW.md)。

HOB 之后还必须有唯一的 gMondrianGpuOwnerProtocolGuid 提供者。
这是项目内部 ABI。当前没有找到 K60 原厂对应的可信实现，固件未安装
模拟提供者。接口定义在 MondrianGpuLease.h。可信 DXE 及其下层须保证：

- GpuAcquire 原子消费当次冷启动票据，取得 PAS13 及 SCM 排他权，
  保证面板持续供电，阻止新提交，完成 GMU 休眠，保留 CX 和总线时钟。
  初始 GBIF 与 TBU 没有停止请求或遗留回执。允许访问五个映射页。
- UEFI 在取得独占后按客户端、AXI 的顺序请求停止，分别验证回执。
  GpuFreeze 在仲裁停止保持期间接管复位并停止两路 TBU。只有此后
  才能由 BDS 采集新快照。拒绝后不得使用其他所有者的资源。
- GpuSeal 需要独立确认互连完成并返回驱动所需的冷状态。跨越
  ExitBootServices 的保证由常驻层维持。UEFI 的协议函数只在 BDS 调用。
- GpuQuarantine 只针对该请求。必须幂等，拒绝其他票据，遇到未完成
  的 SMC 时不得发送新的 SCM 操作。失败时保持复位并禁止重用。
  BDS 自身仅尝试一次，不承诺平台隔离一定成功。

GpuOwner.h 只发送 INFO 查询和 PIL 支持查询，处理 x6 续调。参考
[Linux qcom_scm_pas_supported](https://github.com/torvalds/linux/blob/v6.6/drivers/firmware/qcom_scm.c)
和 install/native.h。支持查询不能取得独占。AdspBoot.c 第 162 行记录了
另一外设支持查询返回零的情况。这里遇零仍拒绝，不推断 PAS13 状态。
双 TBU 采样按照 arm-smmu-qcom.c 第 529–552、645–686 行，
仅在已停止且受信任的窗口中采集。两个空位图本身不保证下游写入可见。
唯一协议、票据回显及 ACPI 校验均无法抵御不可信固件。

## 交接和回退

原厂 mondrian-stock.dts 3e34760 第 17303–17312 行给出两个 TBU。
只使用 0x03DE9000 和 0x03DED000 各 4 KiB，不申请旁边的调试区。
BDS 要求完整 DDR、独立的命令数据库和 ZAP 预留、稳定的供电快照、
OEM7 和 OEM8 安装成功。检查票据、MX/CX 地址及档位后按
install/handoff.inc 输出 64 字节 K9GP。最后安装 K9OK 选择表，
让 GPU0._CRS 返回九段资源。选择表安装失败会尝试撤销 K9GP。
即使撤销失败，七段资源也无法满足驱动的原生映射检查。
两个分支均保留中断 332、336、337。固件交接代码不操作 GPU 寄存器。

## 离线验证

在匹配的 DEBUG_CLANGPDB 构建目录所在仓库执行以下命令。
NATIVE 是 0.4.0.9 构建目录，CHECK 是只用于模拟的目录。

```sh
python3 scripts/test-winpe-ddr16.py "$IMAGE" --k9gp "$NATIVE" --save "$CHECK"
python3 drivers/k60-a730/install/test_native.py "$NATIVE" "$CHECK/synthetic-k9gp.bin"
```

验证镜像内 SEC、BDS 与构建代码一致，执行 ARM64 逻辑并模拟 HOB
及 UEFI 协议。ACPICA 求值两套资源。逐字段清零、无效票据、错档、
错误触摸地址、单项触摸保证、短表、重复授权及两步安装失败均拒绝。
签名 SYS 使用 BDS 输出的模拟表，在模拟硬件和监控器下运行首帧与隔离
测试。还覆盖拒绝或重复的提供者、查询超时、复位丢失、陈旧快照、
未清空的任一 TBU、交接后停止位未释放、GX 状态不符及 TCS3 再次忙碌。
此测试不证明实机安全调用、DRAM 事务完成或 GPU 实际显示。

## 0.4.0.10 常驻服务适配层

MondrianResident.h 实现 revision 2 的 Transition。仅允许受信任的单个
固件实例在发布前设置 Resident.Expected、Epoch、Run。Epoch 和请求
须来自安全侧，后端须自行验证操作次序、跨域排他、供电、冷启动代次
和票据的一次性。结构字段匹配只能检查回执关联，不能鉴别签发者。
HoldReset 返回本次冻结的非零栅栏，DrainFabric 必须等待这个栅栏
覆盖的下游写入完成，CommitCold 必须保持跨 EBS 的独占。
任一步异常都会锁死本地状态并尝试 Isolate。即使 Isolate 失败也禁止
重试授权，此时不能推断硬件已隔离。BDS 可再次请求隔离。

尚无符合上述契约的 K60 安全侧实现。该头文件只接入离线测试，
未注册进 DXE，未创建 HOB，正常启动仍不签发。禁止将测试回调用作
固件后端。测试使用 LLVM 19 与 Unicorn，入口 test 的偏移须为零。

```sh
f=Platforms/Xiaomi/mondrianPkg
mkdir -p ../resident
clang --target=aarch64-none-elf -O1 -mgeneral-regs-only -mno-outline-atomics -ffreestanding -I"$f/Include" -c scripts/test-resident.c -o ../resident/test.o
ld.lld -Ttext=0x10000 --oformat=binary ../resident/test.o -o ../resident/test.bin
llvm-nm ../resident/test.o |head
python3 scripts/test-resident.py ../resident/test.bin
```

### 常驻后端回执更新

私有 K60_RECEIPT 新增 Reservation 和 CompletedFence。前者由可信
后端在 Pin 时建立，在复位、排空和交接时保持相同且非零、非全一。
后者在 Pin 和 HoldReset 时必须为零，仅在确认下游完成后返回对应
冻结栅栏，并在 Commit 再次核对。隔离仍须在 Pin 回执遗失时可运行。
没有修改 ACPI 表或 Windows 驱动 ABI。后端需重新编译。

这些字段只做一致性检查，不能证明后端可信，不能由本地 PAS 状态
或栅栏副本生成。没有找到符合要求的原厂提供者，仍只在模型中使用。
测试为 1 个正常场景和 47 个故障场景。

### 提交后复核

私有后端新增 VerifyPinned。CommitCold 成功后、返回 Seal 票据前，
要求原提供者从安全侧重新查询仍受保护的同一笔保留和排空结果。
操作标识、代次、票据、保留标识和两项栅栏必须匹配。失败则请求隔离。
调用方无法鉴别提供者是否真正重新查询，可信实现仍是部署前提。
回读时刻的检查也不能替代提供者跨 EBS 持续保持排他的承诺。
Windows 和 ACPI 接口未改。模型覆盖 1 次正常交接和 60 项异常。
