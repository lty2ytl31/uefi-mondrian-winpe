# Redmi K60 的 Windows ARM64 图形移植

[0.4.0.0 的动态缓冲区、R2D 提交、事件等待和电脑端验证](BO-IB.md)

本项目自有的驱动、安装器、工具和测试按 [GNU GPL 第 2 版](LICENSE)
（`GPL-2.0-only`）发布。ACPI 固件模板保留 `BSD-2-Clause-Patent`，
外部依赖、微软开发工具及高通微码各自适用原许可。驱动源码仓库不包含微码和签名密钥。

**[ARM64 PE 单文件驱动安装器](PE-SETUP.md)已构建，尚未实机加载或启用硬件加速。**
使用 `K60-Adreno730-PE-Setup-ARM64.exe` 安装测试签名的 KMDF 平台初始化驱动。
系统可能拒绝测试签名。旧检测工具另行保留。本机在 BYDJ PE V4.0.3 中已枚举
`ACPI\K60G0730`。这是项目给 Adreno 730v3 取的设备 ID。设备管理器中的黄色感叹号
表示设备仍有问题。仅凭名称无法确定具体问题码。本轮没有写手机、PE 或 U 盘。

**2026-12-14，0.3.0.0**　[上电、离屏首帧和 Vulkan 后端](RENDER.md)
已通过电脑端测试。模拟 SYS 回读的 24×24 图像和 lavapipe 软件绘制的 576 个像素相同。
ARM64 Turnip 和内核库在模拟环境中完成二值同步与错误传递。原版 Linux Turnip
为 730v3 编译了三份 IR3 汇编。真机仍缺资源和板级服务，尚无通用 WDDM 提交路径。

**2026-12-13 更新**　[上电和首次写回](POWER.md)已接入 0.2.0.0 的 KMDF D0 入口。
[独立构建](PE-SETUP.md#构建和复查)通过 50 组内核库、14 组 PnP、56 组签名 SYS
和 25 组安装器模拟。当前实机模板在资源检查处停止，未触发硬件写入。
实际 GPU 供电、固件认证和写回尚未验证。下表中的用户态组件仍需可工作的 WDDM 后端。

**2026-12-14 更新**　[D7VK 2.5](D7VK.md) 已为 Direct3D 3、5、6、7 即时模式
提供独立的 x86 与 ARM64 兼容库。原有 DXVK 与内核安装器保留。尚未在手机渲染。

## 单文件图形工具

新版位于 `out/winpe-performance/k60-a730/d7vk/K60-Adreno730-ARM64.exe`。
这是 23.6 MiB 的 Windows ARM64 开发工具。运行不需要另装解压软件。
它不注册系统驱动，也不启用硬件加速。内核部分仍是静态库。

| 操作 | 行为 |
| --- | --- |
| 检测图形 | 在临时目录校验并释放 `k60-check.exe` 和 `vulkan_freedreno.dll`，启动独立检测程序。正常关闭结果窗口后清理临时文件 |
| 校验组件 | 在内存中逐个解压并验证 SHA-256，无需选择输出目录 |
| 导出组件 | 默认在 EXE 旁新建 `K60-A730`，约需 70 MiB。可输入其他新文件夹路径，父目录需存在且可写。已有目标会被拒绝。每个文件写完后重新读取并核对哈希 |

导出目录中，`d7vk` 与 `compat` 的兼容库都与检测程序分开，`kernel` 保留基础版和首次提交版
两个独立的内核静态库。两份库供分别链接。没有打包启动镜像、微软系统文件或 GPU 微码。
命令行可使用 `--verify` 或 `--extract "D:\K60-A730"`。成功返回 0，失败返回非零值。

### 构建与验证

仅构建旧版 Direct3D 组件可按[独立构建步骤](D7VK.md#独立构建)生成 ZIP。
下面用已完成图形栈和首次提交构建的工作目录，在新的子目录内生成完整工具。
保留两份原开发包、原始图形组件、源码树和 ARM64 zlib。子目录已创建时可以沿用已有链接。

```bash
set -eu
base="$PWD/out/winpe-performance/k60-a730"
work="$base/d7vk"
mkdir -p "$work"/{artifacts,build,bringup}
for rel in src build/z K60-A730-ARM64-development.zip bringup/K60-A730-first-submit-development.zip; do
    test -e "$work/$rel" || ln -s "$base/$rel" "$work/$rel"
done
for f in "$base"/artifacts/*; do
    test -e "$work/artifacts/${f##*/}" || ln -s "$f" "$work/artifacts/"
done
python3 drivers/k60-a730/prepare.py "$work" "$PWD/out/bydj-pe-v4.0.3/media/sources/boot.wim" --d7vk
bash drivers/k60-a730/runtime.sh "$work" d7vk
bash drivers/k60-a730/portable/build.sh "$work"
python3 drivers/k60-a730/portable/test.py "$work"
```

`portable/pack.py` 固定两份历史归档和组件清单。图形组件来自 `509fd98`，
内核首次提交库来自 `fcc38ef`。构建复用 `turnip.sh` 第 8–13 行的 ARM64 zlib
和 `probe.sh` 第 5–12 行的 LLVM-MinGW 工具。检查了 UniXNU-pong 的 `board.toml`、
`userland/README.md`、`scripts/build-firmware.sh` 和迁移说明，未找到同类 WinPE
单文件实现。封装逻辑见 `portable/app.c`。完整开发源码、上游输入仍在两份开发包中。

本机 `509fd98` 压缩包的 SHA-256 以 `48a36e5e` 开头，历史校验文件记录的是
`8fbd6e3a`。封装前已按包内清单复核全部 107 个条目，并与上版图形工具逐字节核对
两份开发包提供的 14 个组件。脚本仅接受已核对的归档哈希，未改旧归档和校验文件。

本次校验了 24 个内嵌文件，原版 PE 的 EXE 静态导入检查通过 80 项。Unicorn 执行最终
EXE 的 ARM64 入口、检测按钮回调、任务代码和 zlib，8 组场景覆盖校验、导出、
目标已存在、内容损坏、磁盘写满、回读不符、检测启动及启动失败后的清理。
Windows API、文件系统和检测子进程由测试替代，尚未在手机 PE 中运行或验证画面。

## 各条路径能做到哪一步

| 路径 | 已构建的 ARM64 文件 | 当前可验证的范围 |
| --- | --- | --- |
| Vulkan | `vulkan_freedreno.dll`、`k60_turnip.json`、`vulkan-1.dll` | Mesa Turnip ICD 入口与接口协商、Khronos 加载器的导出。实际 GPU 枚举和队列提交未验证 |
| OpenGL | `k60_zink.dll` | Mesa Zink WGL ICD 的上下文、缓冲交换等入口。只加载同目录的 K60 Turnip。尚未创建硬件上下文 |
| Direct3D 11、12 | `k60_d3d11umd.dll`、`k60_d3d12umd.dll` | DXVK 和 vkd3d-proton 的 WDDM 桥。未就绪、错误 API 和其他设备的应答会让 `OpenAdapter10_2` 和 `OpenAdapter12` 返回不支持 |
| Direct3D 3、5、6、7 | `d7vk/x86/` 和 `d7vk/arm64/` 下的 D7VK 和 Vulkan 加载器 | 按应用架构选择，仅支持即时模式，仍需对应的 Vulkan 驱动 |
| Direct3D 8–11 | `compat/` 下的 D3D8、D3D9、D3D10Core、D3D11、DXGI | 独立的 ARM64 DXVK 应用兼容库。需单独的 Vulkan 加载与设备发现环境。尚未在 PE 加载 |
| PE 平台初始化 | `K60A730.sys`、`K60A730.inf`、`K60A730.cat` | 单文件安装器内的 System 类 KMDF 驱动。已在模拟环境中验证供电、时钟、GMU 启动和首帧回读。真机缺少完整资源及板级提供者 |
| 内核 | `kernel/k60-a730.lib` | WDK 静态库，含资源检查、固件解析、冷启动内存准备、供电与带宽表生成、HFI 启动消息和部分只读查询。没有可安装的显示微型端口驱动 |
| 内核冷启动 | `kernel/k60-first-submit.lib` | 新开发包内的 WDK 静态库，覆盖独立页表、GMU 握手、认证调用、CP 首次提交和写回检查。板级服务尚未接入 |
| 固件 | `acpi/GpuResources.asl` | 只链接到单独的资源实验镜像。它和原 GPU 表互斥。手机仍使用原表 |

版本号来自源码和清单。它们不能证明支持某个 Vulkan 版本、Direct3D 功能级别或
OpenGL 扩展集。本轮只编译原生 ARM64。没有构建 x86、x64 或 ARM64X 版本。
没有移植 Adreno 740 平板的显示面板、硬件视频解码或编码功能。

## 实机检测与判据

只读检测时，单独将 `k60-check.exe` 和 `vulkan_freedreno.dll` 放在同一干净目录。
程序显示 ACPI 状态和问题码、系统 DXGI 适配器、Direct3D 9/11/12、WGL 版本与
渲染器，并通过本地 ICD 直接查询物理设备。检测程序不注册驱动，不执行渲染测试。
尚未在手机运行。缺少内核后端时，Turnip 可能枚举到零个设备或返回
`VK_ERROR_INCOMPATIBLE_DRIVER`。GDI Generic、WARP、Microsoft Basic Render Adapter
不能用作 Adreno 加速成功的证据。

**不要把兼容目录合并到系统目录、检测目录或 PE 系统镜像中。** 兼容 DLL 与 Windows
系统组件重名。不要为消除黄色感叹号强制绑定骁龙 X 或 Adreno 740 的 INF。
只读检测不需要复制 `compat/`、内核库或固件。

## 设备边界

- K60 的原厂树 [mondrian.dts 第 17560–17575 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L17560-L17575)
  将设备标为 `qcom,adreno-gpu-gen7-4-0`，芯片号 `0x07030002`。
  第 133–136、769–772、17282–17301、17766–17804 行给出 ZAP 预留区、GPUCC、
  GPU SMMU 和 GMU。原厂树要求 SMMU `qcom,skip-init`，不能按别的平台重置上下文。
- 高通开源 KGSL 的 [adreno-gpulist.h 第 2518–2550 行](https://github.com/qualcomm-linux/kgsl/blob/9ae39989ab1fe8e2bbcbd5245a0dc1e353e72473/adreno-gpulist.h#L2518-L2550)
  对应 2 MiB GMEM、最高存储体位 16、GMU 4.0.7 和三类固件。
  同提交 `adreno.c` 第 117–128、268–276 行给出 SQE 版本和负载偏移。
  `adreno_gen7_gmu.c` 第 27–56、490–548、1054–1080 行与 `kgsl_gmu_core.c`
  第 653–677 行说明分段、预分配和 TCM。寄存器偏移依据 `gen7_reg.h` 第 1131–1132 行。
  消息格式依据 `adreno_hfi.h` 第 11–39、365–374、418–490 行和
  `adreno_gen7_hfi.c` 第 35–145、184–219 行。
- Linux 的 [sm8450.dtsi 第 2427–2450 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8450.dtsi#L2427)
  及第 2517–2549、2569–2598 行用于核对 GPU、GMU、时钟和 SMMU 范围。
  GMU、CX 和时钟寄存器窗口有重叠，候选表用原厂树的一段连续范围覆盖。
  三个中断分别为核心、HFI、GMU 的 GSIV 332、336、337。Windows 转换后的中断
  向量不直接与这些编号比较。表中没有声明 SMMU 故障中断，归属仍需核实。
- [Mesa 设备表第 1146–1164 行](https://github.com/chaotic-cx/mesa-mirror/blob/3b45ed48e81f5237e66199add1d4aaa25150e270/src/freedreno/common/freedreno_devices.py#L1146-L1164)
  将 Adreno 730v3 和 725v1 共用的芯片号列为 FD725。保留对应的
  `QCTDD09112208` 规避措施。不能改用 `0x07030001` 以显示 FD730。
- [高通公开的 Windows 显卡驱动](https://www.qualcomm.com/developer/windows-on-snapdragon/software)
  和 [2026.10.1 发布说明第 1 页](https://apigwx-aws.qualcomm.com/qsc/public/v1/api/download/software/tools/Windows_Graphics_Driver/Windows/ARM64/2026.10.1/release-notes/Qualcomm_Adreno_Driver-v2026.10.1.pdf)
  面向 Snapdragon X 和 X2。未找到支持 K60 的公开 WDDM 成品。旧的
  [qcdx8350.inf 第 111–122 行](https://github.com/WOA-Project/windows_silicon_qcom_lahaina/blob/b15ff64d04a3b7ba3bc11d554f899c751ccf6435/Drivers/Graphics/DXKM/qcdx8350.inf#L111-L122)
  及第 256、277、350–353 行属于其他设备。本项目未使用高通闭源 Windows 驱动二进制。
- [Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD/tree/81469ff50e14d7047e2acfa1d3461534cab6bdfd)
  的 `src/adreno740.h` 第 23–25 行为不同芯片和 3 MiB GMEM。`src/msm.c`
  第 3222–3224、3321–3328 行及 `src/ddi.c` 第 722–731 行供核对通信格式。
  [WDDM 移植层](https://github.com/SharkyWoA/Adreno740-UMD-Mesa/tree/c33f57bd4a866bb2663ab90136973a48f9f06519)
  的 `overlay/src/freedreno/drm/wddm/topazgpu_escape.h` 第 10–15、30、46–49、63–69 行
  与 Mesa `include/drm-uapi/msm_drm.h` 第 50、74–89、130–136 行给出头部和只读参数。
  编译参考 [SharkyWoA-sheng 构建工作流](https://github.com/SharkyWoA/SharkyWoA-sheng/blob/d78bfccd3a942186236f858afa6df80bcd3fcd08/.github/workflows/adreno740-ci.yml)第 261–278、447–590、
  996–1115 行。两个桥的来源与全部版本在 `d3d.lock` 中。
- 已查同 SoC 的 UniXNU-pong `ffdad78` 的 `board.toml`、`scripts/`、
  `migration/` 及 `userland/README.md` 第 23、70、94 行。没有找到可用于本机的
  Windows 图形内核驱动先行实现。

## K60 的 GPU 管理固件通信

内核库的 `a730_power_tables` 只解析调用方提供的 128 KiB 电源命令数据库快照。
本次没有从手机读取该区域。芯片号、表头、区间、条目和电压档位必须通过检查。
库按从低到高的顺序编码关闭状态和 13 档 GPU 频率，另有 3 档 GMU 频率及
12 档 DDR 带宽。候选配置不会改变实际供电、时钟或内存归属。

- [原厂设备树第 67–70 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L67-L70)
  和 `Platforms/Xiaomi/mondrianPkg/Library/MemoryMapLib/MemoryMapLib.c` 第 20 行
  一致。区间从 `0x80860000` 开始，仍是保留内存。数据库结构见
  [Linux cmd-db.c 第 21–124 行](https://github.com/torvalds/linux/blob/v6.17/drivers/soc/qcom/cmd-db.c#L21-L124)和第 266 行。
- [原厂设备树第 17560–17721 行](https://github.com/sm8450-mainline/fdt/blob/3e347601d9e91dd2f1f48e51499823225f7bc0bc/mondrian.dts#L17560-L17721)
  指定初始档位 11、总线档位 2 及频率表。数值还对照了
  [K60 GPU 工作点第 27–103 行](https://git.ltyliu.top/liu/linux-mondrian/src/commit/5655859f9e810ff46ae9c356befd72319b26731f/arch/arm64/boot/dts/qcom/sm8475-xiaomi-mondrian-gpu.dtsi#L27)
  和 [Linux RPMh 等级第 219–239 行](https://github.com/torvalds/linux/blob/v6.17/include/dt-bindings/power/qcom-rpmpd.h#L219-L239)。
  K60 这份树未指定 `qcom,cx-level`。按 KGSL `adreno.c` 第 1090–1096 行、
  `adreno_rpmh.c` 第 225–235 行保留 `0xffffffff`，未套用其他机型的 CX 依赖。
- [高通 GEN7 供电配置第 29–207 行](https://github.com/qualcomm-linux/kgsl/blob/9ae39989ab1fe8e2bbcbd5245a0dc1e353e72473/adreno_gen7_rpmh.c#L29-L207)
  以及同提交 `adreno_rpmh.h` 第 25–58 行、`adreno_rpmh.c` 第 14–148、192–264 行、
  `kgsl_gmu_core.c` 第 1169–1170、1244–1249 行给出资源、依赖与默认频率。
  `kgsl_gmu_core.h` 第 24–30 行和 `adreno_hfi.h` 第 591–634 行规定表的布局。
- [UniXNU-mondrian 的启动顺序第 188–274 行](https://github.com/mzyxsl/UniXNU-mondrian/blob/76552b88441757defce4080a241c2f0ea7464538/drivers/PongAdreno/PongAdrenoGmu.c#L188-L274)
  供核对命令 4、3、14、30 和 10。该项目 `porting.toml` 第 332–347 行说明
  默认关闭这一路径。KGSL `adreno_gen7_hfi.c` 第 236–256、310–386、737–779 行、
  `adreno_gen7_gmu.c` 第 1276–1314 行和 `adreno_hfi.h` 第 434–516 行给出应答、
  默认档位投票和超时规则。

`a730_prepare_boot` 要求冷启动和空队列。`a730_advance_boot` 在收到平台的 HFI
就绪事件后逐条排队。每次仅允许一条待确认命令，检查回显头、序号、错误码和时间。
最后一条 START 还要求平台确认已经获得 GPU 控制权。新版加入寄存器轮询与控制权请求，
中断和故障恢复仍待实现。收到五次模拟应答也不会设置 WDDM 设备就绪标志。

## 内核尚缺的部分

按 [微软 WDDM 架构](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/windows-vista-and-later-display-driver-model-architecture)
和 [StartDevice 接口](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/dispmprt/nc-dispmprt-dxgkddi_start_device)，
仍需对接设备启动和撤销、实机供电与时钟、SMMU 资源分配、可信 PAS13 服务、
应用缓冲区和上下文、队列调度和跨进程同步、抢占和超时恢复。新版固定提交只供内核自检。
KMDF 初始化驱动有独立的 `DriverEntry`、SYS、INF 及本地测试签名。
WDDM 显示微型端口仍未注册。没有映射实机寄存器或写设备。
当前代码不会把测试里的就绪标志传给真实设备。

先在可恢复的实机环境验证离屏提交和读回，再核实 Direct3D、Vulkan、OpenGL 各自的
渲染输出及 GPU 时间戳。桌面加速还需验证 DWM 合成、呈现、显示输出和恢复路径。
任何单独的设备名称、驱动加载、接口协商或导入表检查都不能代替这些测试。

## 离线复现

在 Linux x86-64 上使用 Python 3.13、Clang/LLD 19、LLVM ar、CMake 3.31、
Meson 1.7、Ninja 1.12、GNU Make、Flex、Bison、M4、glslang、pkgconf、ACPICA。
Python 包包括 Mako、PyYAML、packaging、ply、pycparser、pefile 和 Unicorn 2.1。
使用正常的本机构建工具链，或为 Meson 设置 `CC_FOR_BUILD` 和 `CXX_FOR_BUILD`。
检查原版 WIM 还用到 wimlib-imagex。下例从仓库根目录执行。开发包中则从
`source/` 运行，并把 `work` 指向解压后的同级 `work/`。

```bash
set -eu
d="$PWD/drivers/k60-a730"
work="$PWD/out/winpe-performance/k60-a730"
wim="$PWD/out/bydj-pe-v4.0.3/media/sources/boot.wim"
python3 "$d/prepare.py" "$work" "$wim"
bash "$d/turnip.sh" "$work"
bash "$d/opengl.sh" "$work"
bash "$d/d3d.sh" "$work" prepare
bash "$d/d3d.sh" "$work" 11
bash "$d/d3d.sh" "$work" 12
bash "$d/runtime.sh" "$work" loader
bash "$d/runtime.sh" "$work" compat
bash "$d/probe.sh" "$work"
bash "$d/kmd/build.sh" "$work"
```

`prepare.py` 可省略 WIM 参数。首次运行会在私有目录中校验并解压 LLVM-MinGW
20261202 UCRT、Windows SDK CPP 和 WDK ARM64 10.0.28000.3231。完整源码清单见
`prepare.py`、`d3d.lock`、`runtime.lock`。下载内容核对 SHA-256。
更换上游版本或覆盖层时使用全新的工作目录。保留原始 `dist/` 可复用下载。

真实固件集只供本地验证，放在 `$work/firmware/`。六份文件的校验值见
`kmd/firmware.sha256`。SQE 和 GMU 样本来自
[SM8450 共用固件提取树](https://github.com/TheMuppets/proprietary_vendor_xiaomi_sm8450-common/tree/e0a81d91e4a25d66be42c7c1a08e6b374b5af9c3/proprietary/vendor/firmware)，
四份 ZAP 文件来自
[mondrian 固件提取树](https://github.com/TheMuppets/proprietary_vendor_xiaomi_mondrian/tree/3535868a024688fb69067e1e2c701935210f8d68/proprietary/vendor/firmware)。
这些是社区提取件，尚未与用户手机中当前固件逐字节比对。
对应文件与 Windows 系统库、开发工具包、PE 镜像均未放入开发压缩包。

```bash
set -eo pipefail
mkdir -p "$work/logs"
bash "$d/tests/test.sh" "$work" --graphics --acpi | tee "$work/logs/offline.log"
python3 "$d/tests/imports.py" "$work" --graphics --compat | tee "$work/logs/imports.log"
(cd "$work/artifacts" && find . -type f -print0 | sort -z | xargs -0 sha256sum) >"$work/logs/artifacts.sha256"
```

可选变量 `K60_DSDT` 指向已编译的八核 DSDT。完整仓库中可用
`python3 "$d/bundle.py" "$work"` 打包已验证的产物和源码。

## 首版组件的离线验证

- 使用原版 WIM 和单独的应用兼容目录，11 个 ARM64 程序或动态库共 1,960 个导入项
  都找到目标导出，另核对 14 个通过名称查询的 D3DKMT 函数。API 集按该版系统的
  [架构映射](https://learn.microsoft.com/en-us/windows/win32/apiindex/api-set-loader-operation)
  和转发链检查。没有模拟完整的 Windows 加载器。
- Unicorn 执行编译后的 ICD、两个 Direct3D 入口和链接到测试夹具的内核库。
  仅替代测试所需的系统调用。未就绪和参数错误时拒绝开放设备。37 个固件异常样本
  被拒绝。ZAP 中两处 SHA-384 与对应分段相符，仍需设备完成认证。
- GMU 镜像在模拟内存中准备 51 个 4 KiB 页，生成三段 TCM 复制信息。
  HFI 测试覆盖环形队列回绕、空间不足、短包与索引错误。
  两套独立解压的开发工具包生成了逐字节相同的内核静态库。
- ACPICA 分别加载两张 GPU 表与 USB、UFS 表。原表的范围和中断数量缺失位为
  `0x5f8`，候选表为 `0`。范围检查包括原厂 GMU 的完整窗口以及 GMU AO 区间。
  零值只说明本检查涉及的窗口和中断数量满足条件，
  没有验证电源状态、中断路由、寄存器访问权限、共享控制器所有权或实际地址映射。
- 使用合成的命令数据库和 GMU 应答验证 ARM64 库。17 组错误的芯片号、长度或资源
  被拒绝。五条启动消息的载荷、顺序和应答检查通过，另外覆盖了 14 种故障情形，
  包括超时、过期应答、错误事件、缺少控制权确认和损坏的队列。

开源组件保留各自的许可证。开发包的 `licenses/` 和 `work/dist/` 中包含上游
许可文件、对应输入源码和原始声明。SharkyWoA 的 WDDM 覆盖层与桥接代码使用
AGPL-3.0-or-later。K60 文件中的 SPDX 标记适用于相应文件。
