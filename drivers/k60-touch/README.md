# Redmi K60 的 GT9916 触控

2026-12-14 · 0.1.0.2 · Windows ARM64 · KMDF 1.15 · GPL-2.0-only

适用目标为 `mondrian` 16 GB / 512 GB、4 KiB 逻辑扇区和本项目
[单卷 UFS 版 BYDJ PE 4.0.3](../../docs/K60-UFS-BOOT.md)。**仅完成电脑端验证。**
使用配套的新固件和新系统卷。单独启动 EXE 无法给旧 ACPI 增加触控设备。
旧镜像和用户现有文件应分别备份，重写 `userdata` 会覆盖当前系统和其中的数据。
仓库不包含 Windows、用户磁盘镜像、签名私钥或触控固件。

## 没有鼠标时

启动 PE 后，`K60Persist\Prepare.cmd` 会在恢复设置后启动同目录的
`K60Touch.exe`。控制器就绪后即可单击。首次启动、重连和任务栏加载时均不主动校准。
竖屏默认使用路线 A 已实测的 180° 方向。有效的手动设置优先，按分辨率和方向区分。
如果指针方向不对，四指同时轻触再全部抬起，30 秒内单指轻点左上角绿点。
结果保存在 `X:\K60Persist\Touch.ini`。保存失败仍可在本次会话使用。
触控仅在 PE 用户程序运行后生效。

2026-12-15 的 v4 实机反馈确认只有横屏双轴反向。保留路线 A 的竖屏默认值。
横屏时显示方向 1 和 3 分别使用旋转 1 和 3。参见 `touch.h` 第 20–33 行。
`tests/rotation.c` 检查四角、偏离中心的位置、手动覆盖和横屏回退。
只需替换 `X:\K60Persist\K60Touch.exe` 即可更新。请保留旧文件备份。
新程序在下次启动时生效。
UniXNU-pong 的 `userland/README.md` 第 70 行说明未提供触控驱动，
未找到可复用的 Windows 首次点击实现。

| 操作 | 默认指针模式 |
| --- | --- |
| 单指轻点、按住移动 | 单击、拖动 |
| 保持约 620 毫秒后松开 | 右键 |
| 两指上下滑动 | 滚动 |
| 三指同时触屏再全部抬起 | 尝试打开系统屏幕键盘 `osk.exe` |
| 四指同时触屏再全部抬起 | 重新校准 |
| 五指同时触屏再全部抬起 | 切换指针与原生触控模式 |

控制手势取本次同步接触的最多手指数。原生模式向当前 Windows 桌面注入单点和
双点触控，三指及以上留给控制手势。底层最多解析十个触点。UEFI 菜单、登录和
安全桌面不在支持范围内。USB 鼠标路径保留。桌面 `K60-Screen.cmd` 打开
[触点和图形状态](../k60-a730/SCREEN.md)，右上角关闭。

## 触屏没有响应

正常启动时没有绿点。琥珀色提示会显示设备问题码或控制器阶段。
拍下提示即可，不需要进设备管理器。程序在 `X:\K60Persist\Touch.log` 记录状态，
不记录触点位置。设备异常不会阻止桌面继续启动。

| 提示或日志 | 先检查的内容 |
| --- | --- |
| `no-interface`、`pnp` | 固件是否发布 `ACPI\K60T9916\0`，设备问题码、驱动版本、测试签名 |
| `controller 2` | OEM8 电源记录、RSC 版本、TCS 占用或回执 |
| `controller 3` | 引脚配置、复位和输出回读 |
| `controller 4 / 5` | 控制器版本和校验、IC 信息、事件地址及报告结构 |
| `controller 6 / 7` | GT9916 模式切换命令 0x90 / 0x91 |
| `ready 8` | 进入采样状态。仍需检查真实触点与坐标 |
| `controller 10` | 控制器请求复位，重试受限 |

第二个数表示供电路径。0 表示未确认，1 表示初次探测时已上电，2 表示收到投票回执，
3 表示资源检查拒绝，4 表示结果不确定。代码 39 和状态 `0xC0000018` 的旧测试包
已由 0.1.0.2 取代，详见[链接选项对照](../k60-a730/SCREEN.md#加载修复)。

## 板级边界

- 本配置单独发布 [WinPeTouch.asl](../../Platforms/Xiaomi/mondrian/WinPeTouch.asl)。
  仅接收三个独占区段，覆盖 GPIO 16–21、71 以及 APSS DRV2。验证固件交接后先探测已有供电的
  控制器。驱动从 [GpuPower.h](../../Platforms/Xiaomi/mondrianPkg/Library/WinPeDdrAcpiLib/GpuPower.h#L9-L58)
  的 OEM8 中只取得 `ldoc2` 地址，检查唯一性、长度和校验和。
  缺少有效 OEM8 时保留状态接口，禁止映射和探测引脚。仅需投票时才检查当前通道、
  空闲状态和命令回执。供电状态不明时拒绝重试。该配置假定交接后没有别的 RSC
  所有者，未来接入 GPU 电源管理之前必须协调所有权。没有写休眠通道或刷入触控固件。
- [driver.c](driver.c) 在被动级使用 GPIO SPI、轮询 IRQ 和受限复位，通过单一只读请求
  返回定长触点帧。系统和管理员可打开独占接口。退出 D0 恢复已保存的引脚配置。
  不提供物理地址访问、任意寄存器命令或用户指定的电压。未实现平台统一电源管理。
- [protocol.c](protocol.c) 校验版本、变长信息、响应和触点。重复 ID、越界、
  损坏帧和过期接触不能继续按住指针。[desktop.c](desktop.c) 在读取失败、
  切换方向或模式时释放活动输入。原生输入失败时回到指针模式。

## 复现范围

1. 按 [UFS 说明](../../docs/K60-UFS-BOOT.md) 准备工具链、BootShim 和八核 DDR16
   配置，额外传入 `-D MONDRIAN_A730_RESOURCES=1 -D MONDRIAN_TOUCH=1`。
   固件输出为 `Build/mondrianTouchPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd`。
   `scripts/test-winpe-ddr16.py` 的 `--touch-work` 同时核对 GPU、OEM7、OEM8、触控、
   单卷 UFS、DDR16 和 ACPI。默认固件不启用该配置。
2. 在仓库根目录用 `bash drivers/k60-touch/build.sh "$GPU_WORK" "$KEYS" "$KIT"`
   在新目录签名。使用本地 K60 测试证书，WDK 10.0.28000.0、LLVM 和 LLVM-MinGW。
   运行 `bash drivers/k60-touch/desktop.sh "$KIT"` 生成用户程序。
   `python3 drivers/k60-touch/tests/driver.py "$KIT"` 以 Unicorn 执行真正的
   ARM64 驱动代码。19 组模拟覆盖正常和已上电路径、十指报告、校验错误、资源冲突、
   过期回执和恢复。该模型只提供外设和系统服务输入。
3. 仅在标记过的维护虚拟机里，对标记过的旧版 NTFS **新副本** 用 `tests/stage.cmd`
   替换已知哈希的旧 GPU 包并加入触控。保留存储驱动和原引导区。
   用 `tests/volume.py VOLUME KIT SCREEN WORK --gpu-work GPU_WORK --finish-copy`
   完成副本，再去掉 `--finish-copy` 复验驱动仓库、启动入口、工具和清单。
   `tests/desktop.c` 只在临时维护副本向它自己的前台窗口发送合成触点。校准四种方向、
   方向保存、点击、拖动、右键、滚轮和双点注入均已在 ARM64 PE 测试。
4. `tests/bridge.sh` 从固件构建目录取真实 AML，供 AAVMF 测试。
   QEMU 11.1.3 的 BOCHS DSDT 在本次配置下把 PCI 窗口定义为
   `0x10000000–0x3efeffff`，覆盖 K60 的 `0x17a20000`。在该窗口中加入触控表会
   触发虚拟系统盘 0x7B。测试程序只在匹配的虚拟 DSDT 中把上界调整为
   `0x16ffffff` 并更新校验和。真实 SSDT、手机固件和 PE 中均无此调整。
   `tests/pnp.cmd`、`tests/image.cmd` 和诊断 EFI 仅供隔离实验。
   虚拟机没有手机的 GPIO、供电、真实中断或 Goodix 传感器。0.1.0.1 在没有
   OEM8 的虚拟机里初始化时出现 0x124，仅加载触控表也可复现。0.1.0.2 把 OEM8
   检查提前到访问任何寄存器之前。

## 依据

- [K60 设备树](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L11995-L12037)
  及同文件 4812–4878、5312–5321、5671–5686 行。
  [linux-mondrian 触控板级说明](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-touch.dtsi#L7)
  第 7–63 行给出 GPIO 71、PM8350C L2、复位和 14400 × 32000 坐标范围。
- 同一 Linux 提交的 `drivers/input/touchscreen/goodix_berlin_core.c` 第 67–76、
  254–287、326–359、422–477、490–526、569–663 行和 `goodix_berlin_spi.c` 第 19–35、
  54–75、168–173 行描述协议。`drivers/pinctrl/qcom/pinctrl-sm8450.c` 第 13–44、
  1429–1434、1484 行与 `sm8450.dtsi` 第 3957–3962 行用于核对引脚。
  `drivers/soc/qcom/rpmh-rsc.c` 第 157–194、394–404、998 行和 `cmd-db.c`
  第 21–124 行用于核对 TCS 和记录结构。
- UniXNU-mondrian `76552b8` 的 `patches/xnu/*-pong-touch-console.patch`
  第 579–609、611–748、812–859 行及 Goodix resume 补丁第 1–24 行用于核对时序。
  同一触控补丁第 265–275 行的 Pong 电源配置与 K60 不同。
  在 UniXNU-pong `ffdad78` 的板级、用户态、脚本和迁移说明中没有找到可复用的 Windows 实现。
- Windows 接口参考 [CM_Get_DevNode_Status](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_get_devnode_status)
  和 [InjectTouchInput](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-injecttouchinput)。
