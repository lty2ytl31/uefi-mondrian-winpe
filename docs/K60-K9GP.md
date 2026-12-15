# K60 UEFI 与 0.4.0.9 的 GPU 交接

本配置在八核 DDR16、WinPE USB、UEFI UFS、单卷 userdata、
A730 资源和触摸配置基础上增加 `-D MONDRIAN_K9GP=1`。
产物在 Build/mondrianK9gpPkg。旧配置保持独立。无需修改 PE。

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
现有两套驱动没有共用锁，不能自行置位。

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
测试。此测试不证明实机安全调用、DRAM 事务完成或 GPU 实际显示。
