# K60 触控画布与图形状态

2026-12-14 · Adreno 730v3 · 0.4.0.1 · GPL-2.0-only

打开桌面的 `K60-Screen.cmd` 或 `X:\K60GPU\K60-Screen-ARM64.exe`。在中间的
画布按住拖动，右上角可以关闭。支持鼠标和 Windows 触控事件。界面显示当前触点、
最近一个验证通过的栅栏、资源计数和当前状态。上电、初始化、硬件绘制都没有在手机上验证。

## 如何判断结果

- 橙色的「GDI · 未验证硬件绘制」表示窗口在使用软件画布。下面一行给出当前缺少的条件。
  在模拟器里即使两份 SSDT 已安装，也没有真实的 OEM7 电源数据。
- 驱动至少要收到 7 段内存资源和 3 个中断。还要有匹配的 OEM7、独占板级提供者、
  成功的 D0 初始化以及通过检查的首帧。模拟测试使用的板级接口只存在于宿主测试。
  目标还需要对电源、带宽、时钟、SMMU、PAS13 和复位负责的 Windows 提供者。
- [present.c](render/present.c#L35-L110) 满足前置条件才从应用目录加载
  `vulkan_freedreno.dll`。触点生成 128 × 128 的清屏和实色矩形，由 `K60EncodeR2D`、
  `K60SubmitPM4` 走[专用提交路径](BO-IB.md)。每次确认栅栏递增、尺寸、全部
  16,384 个像素及提交后的设备状态，才显示「Adreno 730 · 二维回读通过」。
  最后的窗口呈现仍使用 GDI。指针抬起后恢复空画布，保留最近通过的栅栏。
- 该窗口不能证明 Windows 桌面、通用 Vulkan、Direct3D、D7VK 或 OpenGL 已经加速。
  现有 GPU 驱动是系统类 KMDF 驱动。通用应用还缺完整的 WDDM 图形驱动和呈现路径。
  参见 [Microsoft WDDM 功能说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/wddm-driver-and-feature-caps)。

## 加载修复

在本次 ARM64 BYDJ PE 28000.1450 的 AAVMF 测试里，旧 GPU 和触控两个设备都匹配了
INF，却报代码 39，状态 `0xC0000018`。对同一套触控目标文件使用同一证书比较
八种链接方式。单独指定 `/tsaware:no` 就能让测试服务进入 RUNNING。三个成功组合均
清除了 `IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE`。0.4.0.1 的
[链接脚本](install/kmd.sh) 和 [SYS 断言](install/test_driver.py#L18-L24) 固定这项差异。
结论限于此次映像、链接器和 PE 环境。未更改 IB 协议，旧的 0.4.0.0 加载结果不能代表修订版。
[虚拟机对照实验](https://github.com/lty2ytl31/uefi-mondrian-winpe/tree/1e8c94d0623f9d1da276f35030a5245fc85818d5/drivers/k60-touch/tests)
仅在标记过的临时 PE 中运行。

## 编译和复测

从仓库根目录使用准备好的 LLVM-MinGW 编译画布。生成的 EXE 应与
`vulkan_freedreno.dll` 放在同一目录。驱动、依赖、上游固定输入和授权说明见
[BO-IB.md](BO-IB.md)。单 EXE 仅包含驱动安装器，不能替代板级服务。

```sh
aarch64-w64-mingw32-clang -std=c11 -O2 -Wall -Wextra -Werror -municode -mwindows \
  drivers/k60-a730/render/present.c -static -luser32 -lgdi32 -lcfgmgr32 \
  -Wl,--no-insert-timestamp -o "$WORK/K60-Screen-ARM64.exe"
```

先运行 `tests/first.sh` 构造 `bringup` 测试输入，构建并签署本地包，再以工作目录为
参数按顺序运行 `install/test_driver.py`、`test_power.py`、`test_setup.py`、`test_ib.py`。
上电测试为安装器生成首帧样本。本轮分别通过 14 个设备、74 个上电与故障场景、
30 个安装器场景，以及 5 次有效提交、17 个非法流和额外回读故障。外设响应均由模型给出。
公开仓库只放源码和文档。微码、Windows 文件、签名密钥及本地镜像均不在仓库内。

## 优先处理桌面显示

kmd/desktop.c 的 A730DesktopPresent 是同步 CPU 参考实现，编入普通
k60-a730.lib。只处理单源、独立且稳定的已映射 BGRA 缓冲区。调用方
负责源缓冲区长度、页面驻留、模式切换互斥及显示所有权。移动区域取自
当前完整源图。按 [VidPN 角度](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmdt/ne-d3dkmdt-_d3dkmdt_vidpn_present_path_rotation)
逆时针旋转。没有注册显示设备，不能覆盖原有显示驱动。

在已有 WDK 开发环境中，out 指向含 tools 的独立输出目录。
从 drivers/k60-a730 执行以下命令。

```sh
bash kmd/build.sh "$out"
lld-link /dll /noentry /nodefaultlib /machine:arm64 /export:A730DesktopPresent /out:"$out/test.dll" "$out/build/kmd/desktop.obj"
python3 tests/desktop.py "$out/test.dll"
```

下阶段须核对固件显示交接和 VidPN，另行验证 GPU 对整帧或脏区
复制的栅栏与像素结果。仅有显示输出、CPU 拷贝或显示专用驱动
不能证明 DWM 硬件合成。仍需可用的 GPU 授权、WDDM 渲染与用户态
驱动，实机需确认桌面合成提交确实由 Adreno 完成。通用游戏和
应用的 3D 兼容工作留到 Windows 11 安装后。

## K60 POST 与局部复制实验

A730PostAcquire 通过 DxgkCbAcquirePostDisplayOwnership 接收显示参数。
仅接受 mondrian.dsc 第 179–181 行的 1440×3200 和可用的 32 位
BGRA 布局。整个映射必须位于 MemoryMapLib.c 的 Display Reserved 内。
参见 [Microsoft POST 交接约定](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/dispmprt/nc-dispmprt-dxgkcb_acquire_post_display_ownership)。
调用方须先核实实际显示设备关联、缓存属性、映射权限和独占，
从 VidPN 设置旋转并串行化提交及停止。对象须从全零初始化开始。
仅在 GPU 停止且已拆除对应 IOVA 后允许正常释放。

A730PostPresent 将脏区和移动目标从当前桌面 CPU 暂存到独立上传区。
参照本地 Mesa freedreno/registers/adreno/adreno_pm4.xml:1446
与 vulkan/tu_device.cc:2488，按物理行编码 CP_MEMCPY，每批最多
32 行。只支持内核持有的独立 32 位 IOVA 范围。同步提交者负责
核对实际页映射、禁止物理别名、缓存同步、栅栏和故障排空。
提交失败后保留映射并禁止 CPU 回退，尚无在线解除隔离路径。

在上一节链接命令增加 /export:A730PostAcquire /export:A730PostRelease
/export:A730PostPresent 后，额外运行 python3 tests/post.py "$out/test.dll"。
WDK 28000 模型使用模拟回调和解释执行复制包。未注册 Windows
显示设备，未接通实际 GPU 队列，未实现 DWM 合成。禁止直接将
此静态库当作驱动安装。没有修改横屏输入、UFS、固件或 PE。

## POST 到 GPU 队列联调

仅 kmd/build.sh 的 --first 静态库包含以下实验路径。
kmd/first/register.c 对拥有设备生命周期的 miniport 提供
DxgkInitializeDisplayOnlyDriver 注册调用和失败回滚。依赖外部
DriverEntry、PnP、电源、VidPN 和故障显示回调。测试回调只编入
first.dll，不随静态库交付。未生成可安装的 Display 类设备。
参见 [Microsoft 显示驱动入口](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/driverentry-of-display-miniport-driver)。

display.c 的 A730DisplayStart 要求完成首帧、授权有效、同一个
Dxgkrnl 设备句柄并取得 POST 映射。A730PresentDisplayOnly 在
PASSIVE_LEVEL 同步提交，检查启动代次和独占权。调用方负责设备
生命周期串行化、稳定源缓冲区和独立的非分页暂存区。禁止和原
KMDF 驱动同时拥有硬件。启动代次只能拒绝过期上下文，不能签发
K9GP。正常启动仍缺少可信安全侧提供者。

post.inc 重新构建 CP_MEMCPY，临时 SMMU 域加入第四个映射范围，
覆盖每批首尾行之间的连续页，含页内非更新像素和行间空隙。
上传区只读，显示区读写且不可执行。复用 ib.inc 的 OOB、切表、
门铃、栅栏、恢复和故障保留逻辑。空闲环尾不足时以 CP_NOP 补齐。
单次提交失败可能已有部分行更新。隔离后不得复用、释放或改用 CPU
写入，须由外部复位排空。每批分配连续内存并切表，吞吐量未测。
当前同步复制未处理垂直同步、撕裂、热插拔和显示电源恢复。

从驱动目录执行 bash tests/first.sh WORK，再执行
python3 tests/queue.py WORK。模型测试注册表项缺失、注册失败、
重复注册、拒绝过期代次、丢失独占、1440 像素跨页、末行局部更新、
环形队列回绕和错误栅栏。静态库不包含模型。未验证实际显示缓存
一致性、真实 GPU 或 Windows 加载。DWM 硬件合成仍需 WDDM 渲染
设备、显存管理、调度和用户态驱动。显示专用呈现只复制已有图像。

## K60Panel 独立显示微型端口

K60Panel.sys 通过 DxgkInitializeDisplayOnlyDriver 注册显示专用回调。
设备支持添加、启动、停止、交还 POST、移除、适配器和子设备查询、
电源切换及系统显示。固定内屏通过 RecommendMonitorModes 公布模式，
无 EDID 时返回 STATUS_MONITOR_NO_DESCRIPTOR。

启动时同时核对 POST 所有权、K60 显示保留区和设备获分配的可写
内存资源。必须有唯一完整匹配范围，长度按实际行距计算。缺失或
不足时拒绝映射。解除映射失败保留记录供重试。实际 Windows 是否
为此设备分配对应范围尚待验证。

VidPN 支持单源单目标、功能推荐、共功能枚举、路径更新和可见性。
物理输出固定为 1440×3200，32 位像素。逻辑源在 0° 和 180° 时为
1440×3200，在 90° 和 270° 时为 3200×1440。提交失败保留旧模式。
PresentDisplayOnly 使用 CPU 复制和旋转脏矩形。此前的 GPU 队列
仍独立，未验证 DWM 硬件合成。

WDK 10.0.28000.0 dispmprt.h 中的
[KMDDOD_INITIALIZATION_DATA](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/dispmprt/ns-dispmprt-_kmddod_initialization_data)
没有 SetVidPnSourceAddress 槽。A730SetVidPnSourceAddress 仅在离线
测试中直接调用，限制为当前 POST 地址。向 dxgkrnl 注册地址切换
还需完整 WDDM 驱动和显存分配支持。

在驱动目录使用配置好 WDK 和 LLVM 的工作目录 WORK 执行
`bash kmd/dod.sh WORK` 和 `python3 tests/panel.py WORK`。
测试读取构建生成的 obj/dod.map，在 Unicorn 中执行 ARM64 SYS，
模拟内核和 dxgkrnl，检查注册、资源失败、模式回滚、引用释放、
四方向像素及停止重试。重新构建可恢复测试所需的符号映射。
产物未签名，不包含 INF 或 CAT。测试未在 Windows 中加载驱动。

### 第二阶段：K60Panel 队列路由、修复与隔离回退

K60Panel.sys 已修复构建与运行时边界问题：链接参数补齐 `/tsaware:no`、
`/release`、`/subsystem:native,10.0`、`/opt:ref`、`/opt:icf`，编译参数
补齐 `-mno-implicit-float` 与 `-fstack-protector-strong`，实测 PE 头
`TSAWARE=False` 且校验和非零。PASSIVE_LEVEL 回调改用 `FAST_MUTEX` +
`KEVENT` 串行化以保持调用 dxgkrnl 与读取源表面时处于 PASSIVE_LEVEL，
而 `SystemDisplay*`、`ResetDevice` 与 `A730SetVidPnSourceAddress` 保持无锁。
`TranslatedResourceList` 在存在内存资源时仍做唯一完整可写范围校验，
在纯显示设备未分配内存资源时回退到 GOP 保留区（`0xb8000000..0xbab00000`）
边界校验。VidPN 源模式与 `a->post.info.ColorFormat` 对齐，同时支持
`A8R8G8B8` 与 `X8R8G8B8`。

`DxgkDdiPresentDisplayOnly` 已通过 `kmd/panel_queue.inc`（`A730PanelAttach`
/ `A730PanelDetach`）接入 `A730QueuePresent`（GPU `CP_MEMCPY` 队列）。
状态机按 `Detached -> Attached -> Draining -> Isolated` 转换：队列就绪时
分批提交脏矩形与移动矩形并等待栅栏完成；发生权限丢失、OOM 或栅栏超时
时先确认硬件停止并排空 DMA，再解除隔离回退到 `A730DesktopPresent` CPU
路径，避免 CPU 与未停止的 GPU DMA 并发改写帧缓冲。执行
`python3 tests/panel_queue.py WORK` 可在单一 Unicorn ARM64 地址空间中
联合验证 K60Panel.sys 与模拟 GPU（含同次恢复回退与延迟排空重试）。

### 第三阶段：K60Panel 离线驱动包、测试签名与冲突审计

新增 `kmd/K60Panel.inf`（`Class=Display`、`FeatureScore=F9`、`ACPI\K60P1440`、
服务名 `K60Panel`、`ErrorControl=0`，无 KMDF 依赖）、`kmd/package_panel.sh`
与 `tests/check_panel_package.py`。打包脚本复用现有测试证书（拒绝静默生成新密钥），
生成 UTF-16LE BOM INF、签名版 `K60Panel.sys`、PKCS#7 目录 `K60Panel.cat`
与 `K60Test.cer`，并在电脑端自动校验 PE 头（`TSAWARE=False`、校验和与签名目录）、
23/23 WinPE 28000 内核导入、`osslsigncode` 验签、CTL 成员哈希以及全仓库 INF
服务名/设备 ID 零冲突。所有验证均在电脑端离线完成，未刷机、未修改原版 PE 和 UEFI。

### 第四阶段：完整 WDDM 1.2 渲染与显存管理框架（K60Wddm.sys）

在 `feat/k60-wddm-render` 分支新增完整 WDDM 1.2 内核渲染与显存管理微型端口原型
（`kmd/wddm_render.h`、`kmd/wddm_mem.inc`、`kmd/wddm_sched.inc`、`kmd/wddm_full.c`、
`kmd/wddm_full.sh` 与 `tests/wddm_full.py`），通过 `DxgkInitialize` 注册
`DRIVER_INITIALIZATION_DATA`（`Version = DXGKDDI_INTERFACE_VERSION_WIN8` / `0x300E`），
在复用 `vidpn.inc` 与 `FAST_MUTEX`+`KEVENT` 串行化框架的同时补齐以下完整 WDDM 回调：

- **显存段与能力上报（`wddm_mem.inc`）**：`DxgkDdiQueryAdapterInfo` 支持
  `DRIVERCAPS`（36 位寻址、2 个 GPU 引擎节点、Paging/Preemption 能力）、
  `QUERYSEGMENT3` 两阶段查询（段 1 为 1 GB CPU 可见缓存一致共享系统内存孔径段，
  段 2 为 40 MB GOP 线性帧缓冲段）、`GPUVERSION`（`Qualcomm Adreno 730`）与
  `DISPLAY_DRIVERCAPS_EXTENSION`；实现 `GetStandardAllocationDriverData`
  （SharedPrimary/Shadow/Staging/GDI）、`CreateAllocation`（含多分配资源与 OOM 回滚）、
  `DestroyAllocation`、`DescribeAllocation`、`OpenAllocation`/`CloseAllocation` 以及
  `BuildPagingBuffer`（`TRANSFER`/`FILL`/`MAP_APERTURE_SEGMENT`/`UNMAP_APERTURE_SEGMENT`）。
- **设备/上下文调度、TDR 与正式翻转（`wddm_sched.inc`）**：实现 `CreateDevice`/`DestroyDevice`、
  `CreateContext`/`DestroyContext`（Node 0 = 3D 渲染节点、Node 1 = Copy 引擎节点）、
  `Render`/`Present`/`Patch`、DIRQL 安全无锁 `SubmitCommand`/`PreemptCommand`/`QueryCurrentFence`
  （通过 `DxgkCbNotifyInterrupt` 与 `DxgkCbQueueDpc` 上报完成/抢占栅栏）、
  `ResetFromTimeout`/`RestartFromTimeout`/`CollectDbgInfo`（TDR 隔离与恢复）、
  正式 `DxgkDdiSetVidPnSourceAddress`（支持 Primary Allocation 翻转与 GOP 兜底校验），
  以及 `ControlInterrupt`/`GetScanLine`/`InterruptRoutine`/`DpcRoutine`。
- **电脑端离线验证结果**：`clang -Wall -Wextra -Werror` 零警告零错误编译生成
  `K60Wddm.sys`（28 KB，`Machine=0xaa64`、`Sub=1.10.0`、`TSAWARE=False`、校验和 `0xbcbd` 有效、
  17/17 WinPE 28000 `ntoskrnl.exe` 导入零缺失）；`python3 tests/wddm_full.py` 在 Unicorn ARM64
  下 **55/55 项检查全过、0 池内存泄漏、0 映射泄漏**。
- **距离实机 DWM 硬件合成与任务管理器 GPU 页的剩余缺口**：
  1. 需补充 WDDM 2.0 虚拟地址/页表回调（`DxgkDdiCreateProcess`/`GetRootPageTableSize`/`UpdatePageTable`）；
  2. 需提供用户态 ARM64 UMD（D3D11/D3D12，如 `K60UmdArm64.dll`）以配合桌面窗口管理器（DWM）渲染；
  3. 需对接实机 `K60A730` GPU 真机上电（解决 `start_cx()` `BUSY`）与硬件环形缓冲区/中断提交。

### 第五阶段：WDDM 2.0 GpuVA / 页表框架与 ARM64 UMD 骨架

在 `feat/k60-wddm-render` 分支进一步将 `K60Wddm.sys` 升级至 **WDDM 2.0**
（`DXGKDDI_INTERFACE_VERSION_WDDM2_0` / `0x5023`，`wddm_va.inc`），并新增 ARM64
用户态显示驱动（UMD）骨架（`umd/umd_arm64.c`、`umd/umd.sh`、`tests/umd_arm64.py`）：

- **WDDM 2.0 GpuVA 与页表回调（`kmd/wddm_va.inc`）**：
  - `QueryAdapterInfo` 补充 `DXGKQAITYPE_UMDRIVERPRIVATE`、`DXGKQAITYPE_GPUMMUCAPS`
    （36 位 GpuVA、3 级 4 KB 页表、支持只读/不可执行属性）与 `DXGKQAITYPE_PAGETABLELEVEL_DESC`
    （`6/9/9` 位三级索引）。
  - 实现 `CreateProcess`/`DestroyProcess`、`GetRootPageTableSize`/`SetRootPageTable`、
    `MapCpuHostAperture`/`UnmapCpuHostAperture`（批量预校验 + 失败原子回滚）以及
    `BuildPagingBuffer` 的 `UPDATE_PAGE_TABLE`（PM4 `CP_MEM_WRITE` + `CP_WAIT_FOR_IDLE` 编码）
    与 `FLUSH_TLB` 编码。
- **ARM64 UMD 骨架（`umd/umd_arm64.c` -> `K60UmdArm64.dll`）**：
  - 导出 `OpenAdapter10_2` 与 `OpenAdapter`，实现 `CalcPrivateDeviceSize`、
    `CreateDevice`、`DestroyDevice`、`GetSupportedVersions`、`GetCaps` 与 `CheckFormatSupport`
    适配器/设备生命周期骨架，编译零警告零错误（4,608 B，`TSAWARE=False`、校验和 `0x8acb` 有效）。
- **电脑端离线验证**：
  - `K60Wddm.sys`（31,232 B，`TSAWARE=False`、校验和 `0xa2bb` 有效、17/17 WinPE 28000
    `ntoskrnl.exe` 导入零缺失）；
  - `tests/wddm_full.py` **90/90 项检查全过**、原有 55 项回归（`legacy.log`）全过；
  - `tests/umd_arm64.py` 覆盖 `OpenAdapter10_2` -> `CreateDevice` -> `DestroyDevice` ->
    `CloseAdapter`、`GetCaps`、`CheckFormatSupport`、`OpenAdapter` 与 2x16 槽位，**0 泄漏全过**。

