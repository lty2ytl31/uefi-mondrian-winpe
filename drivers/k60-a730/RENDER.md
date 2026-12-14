# Adreno 730v3 的首帧和 Vulkan 后端

2026-12-14，Redmi K60，SM8475，BYDJ PE V4.0.3 ARM64，平台驱动 0.3.0.0。
本次全部在 Linux x86-64 电脑上完成。没有启动手机。尚无实机 GPU 上电、
微码执行、屏幕输出或性能数据。

## 哪些部分已经验证

| 路径 | 执行的代码 | 结果和限制 |
| --- | --- | --- |
| Windows 平台驱动 | 测试签名 ARM64 SYS 的 D0 入口、供电、SMMU、GMU、CP 与图像校验 | 在模拟的板级服务和外设上完成一幅 24×24 图像。GMU、SQE、认证和实际像素写入均由测试模型代替 |
| Windows Vulkan 后端 | 实际 ARM64 Turnip DLL 的适配器探测、DRM 同步函数、Mesa `vk_sync` 和内核静态库 | 模拟 WDDM 传输，检查 64 个二值同步对象、等待和首帧结果。内核工作线程由测试代码发起 |
| 目标着色器 | 原版 Linux Turnip 和 Mesa no-op DRM，以 `FD_CHIP_ID=07030002` 建立图形管线 | 编译 VS、FS 和 Binning VS，录制 32 次绘制与回读命令。到 `vkEndCommandBuffer` 截止，不提交 |
| PC 像素对照 | Linux lavapipe 的实际 Vulkan 图形队列 | CPU 运行同一组 SPIR-V，576 个像素与模拟 SYS 快照逐字节相同 |
| Windows 测试程序 | `K60-Vulkan-ARM64.exe` 和相邻 `vulkan_freedreno.dll` | 已交叉编译并核对原版 PE 导入，尚未在 Windows 执行。要求匹配的集成 GPU 和 Turnip，拒绝 CPU 设备 |

**当前限制**　现用固件 `e449815` 只有 3 段内存、1 个中断，缺项 `0x5F8`，
没有 OEM7。使用该资源表模拟时，内核在上电前停止。完整候选表也仍需 Windows
板级服务独占管理电源、复位、共享时钟、带宽、SMMU 路由和 PAS13。
[板级接口](POWER.md#板级接口与恢复)尚无可用于这台手机的真实提供者。

安装器中的 KMDF 驱动提供只读状态与固定图像。它不注册 WDDM 显示微型端口。
WDDM 静态库与 Turnip 之间已实现部分通信。生产环境还需要设备和队列生命周期、
显存对象与进程隔离、受保护的命令提交、调度、中断及故障恢复。当前没有把
`vkQueueSubmit` 送入 K60 硬件。应用显示还需要呈现路径。

## 上电和首帧

1. `kmd/first/rails.c` 第 172–203 行和 `windows.c` 第 125–155 行复查
   GPLL0 和 CFG AHB，拒绝停钟或全 1 的状态。GMU 握手后间隔采样两次 GX，
   同时复核 CM3、HFI。独占权丢失后停止继续访问。
2. `kmd/first/offscreen.inc` 固定使用 32 KiB 环，写指针依次为
   `10 → 12 → 23 → 563`。前三段完成初始化、认证切换和独立写回。
   第四段使用 A7xx R2D 填充 32 个有重叠的矩形。目标为 SCRATCH 页内偏移
   256、行距 128 的线性 RGBA8，实际每行 96 字节。CPU 只预置保护值。
   不接受来自应用的寄存器、地址或任意命令包。
3. 在通知 CP 执行第四段前以及回读时检查两域的 DMA 映射。完成标记在
   SHADOW 页内偏移 64，避开两个读指针和第一道栅栏。等待独立序号、
   读写指针一致且硬件空闲。逐像素核对，并校验每行尾部和前后保护区。
   通过后释放 OOB 请求。失败时沿用板级复位和 DMA 停止确认。
4. 只有在核心阶段 16、授权有效、图像代次与本次启动一致时才提供快照。
   `K60_STATUS_IOCTL` 的 ABI 为 `0x07300003`，长 80 字节。
   `K60_FRAME_IOCTL` 仅返回 32 字节头和 2304 字节像素。安装器重新读取并
   检查图像。正常样本 FNV-1a 为 `2aee6b69`，RGBA 的 SHA-256 为
   `d8f99039bf1386b7f4cc78b134adfafb3992bb1641a105606e3928767f6de937`。

## Turnip 和 WDDM

- `port.py` 和 `query.inc` 在 PnP 匹配后检查 MSM 至少 1.6、GPU 730、
  芯片号、2 MiB GMEM、基址、最高存储体位、二值同步能力和私有协议。
  移除参考实现的虚构同步应答、740 统计提交和固定四环优先级改写。
  不向 Windows 客户端声明原生时间线或 Linux 同步文件导入导出。
- `sync_wire.h`、`binary.inc` 和 `kmd/binary.c` 通过 `0x7301` 传递
  276 字节内联请求，最多 64 个对象。内核按设备隔离句柄，校验整批输入后才
  修改状态。用户态处理绝对超时，内核只查询当前状态。等待提交与等待完成分开。
  `kmd/first/synced.c` 使用私有序号关联这一帧。旧回调、重用句柄、错误设备、
  失电、图像超时、像素损坏和 SMMU 故障均不能产生成功通知。
- `tests/session.py` 在两个 ARM64 模拟环境之间按字节转发请求。系统 API、
  WDDM 句柄、时钟和设备均受控。测试夹具提供模拟就绪状态，实际驱动没有
  自动设为就绪。工作线程只能执行固定首帧，不能由用户请求调用。
- `tests/turnip.py` 运行 Windows DLL 的五个 A7xx 输出函数，核对与驱动一致的
  490 个命令字。该计数不包括独立的 CCU 初始化、等待和栅栏。测试依赖编译器
  生成的私有布局，按 `.text` 摘要限定版本。未知版本会打印跳过原因，
  设置 `STRICT_PM4=1` 可把跳过视为失败。

## 离线复查

从源码根目录运行。先按[安装器构建说明](PE-SETUP.md#构建和复查)准备六份微码和
原版 PE。另需[交叉构建依赖](README.md#离线复现)、SPIR-V Tools、Linux Vulkan
加载器与 lavapipe。使用新目录，先准备完整图形依赖，避免与仅安装器使用的
zlib 解压目录混用。不要向外发布含微码的安装包或本机密钥。

```bash
set -euo pipefail
d="$PWD/drivers/k60-a730"
p="$PWD/out/winpe-performance/k60-a730/render"
media="$PWD/out/bydj-pe-v4.0.3/media"
python3 "$d/prepare.py" "$p" "$media/sources/boot.wim"
bash "$d/turnip.sh" "$p"
bash "$d/install/verify.sh" "$p" "$media"
v="$p/artifacts/vulkan_freedreno.dll"
python3 -B "$d/tests/session.py" "$p/bringup" "$v"
bash "$d/render/verify.sh" "$p" "$v"
```

`LVP_ICD` 可指定本机 lavapipe 的 JSON。参考图由实际读取的 RGBA 放大 10 倍，
写至 `checks/offscreen.png`。测试要求 CPU 在只选 730v3 的路径上被拒绝。
另用未修改的 Mesa 编译 Adreno 指令。需本机 libdrm 开发包与 pkg-config。
下面的命令只在新目录运行一次，使用已由 `prepare.py` 校验的原始源码包。

```bash
n="$p/ir3"
mkdir -p "$n/src"
tar -xzf "$p/dist/mesa.tar.gz" --strip-components=1 -C "$n/src"
meson setup "$n/build-host" "$n/src" --wrap-mode=nodownload \
    -Dbuildtype=release -Doptimization=2 -Dplatforms= -Dgallium-drivers= \
    -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dtools=drm-shim \
    -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled \
    -Dglx=disabled -Dllvm=disabled -Dspirv-tools=disabled -Dmicrosoft-clc=disabled \
    -Dvideo-codecs= -Dzstd=disabled -Dxmlconfig=disabled -Dbuild-tests=false \
    -Dshader-cache=enabled -Dgbm=disabled -Dglvnd=disabled -Dshared-glapi=disabled
ninja -C "$n/build-host" src/freedreno/vulkan/{libvulkan_freedreno.so,freedreno_icd.x86_64.json} \
    src/freedreno/drm-shim/libfreedreno_noop_drm_shim.so
bash "$d/render/ir3.sh" "$p" "$n/build-host"
```

`checks/turnip-ir3.txt` 保存最终汇编。目标芯片号 `0x07030002` 在 Mesa 中
显示为 Adreno 725，和 730v3 共用表项。740 对照组使用 `0x43050a01`，
在创建设备前被拒绝。Windows 版应用、DLL 和 13 个动态 D3DKMT 名称的导入
分别核对 40、250 和 13 项，均能在原版 PE 中解析。导入检查不执行 Windows。

## 依据

- [Mesa 芯片表](https://github.com/chaotic-cx/mesa-mirror/blob/3b45ed48e81f5237e66199add1d4aaa25150e270/src/freedreno/common/freedreno_devices.py#L1146-L1164)
  第 747–758、1146–1164、1250–1253 行。原版 `tu_device.cc` 第 1335–1338 行
  填写 Vulkan 设备标识。原版 `tu_knl_drm_msm.cc` 第 1335–1402 行读取 MSM 参数。
- 同提交 [tu_clear_blit.cc](https://github.com/chaotic-cx/mesa-mirror/blob/3b45ed48e81f5237e66199add1d4aaa25150e270/src/freedreno/vulkan/tu_clear_blit.cc#L656-L766)
  第 287–305、427–501、656–766、797–821 行。参考 `tu_cmd_buffer.cc` 第 432–447、
  732–797、2233–2254 行，`common/fd6_gmem_cache.h` 第 66–81 行和
  `common/freedreno_gpu_event.h` 第 115–121 行。
- 同提交 `src/vulkan/runtime/vk_drm_syncobj.c` 第 213–364、662–710 行，
  `src/util/u_sync_provider.c` 第 62–85、119–149 行和
  `include/drm-uapi/drm.h` 第 763–774、894–946、988–992 行。
  [社区 Windows 移植层](https://github.com/SharkyWoA/Adreno740-UMD-Mesa/blob/c33f57bd4a866bb2663ab90136973a48f9f06519/overlay/src/freedreno/drm/wddm/fd_wddm.c#L933-L939)
  第 128–214、262–285、623–674、731–751、933–939、949–1028 行。
  [社区 740 内核实现](https://github.com/SharkyWoA/Adreno740-KMD/blob/81469ff50e14d7047e2acfa1d3461534cab6bdfd/src/msm.c#L2304-L2358)
  第 2231–2232、2304–2358、2451、3222–3241、3390–3403 行。K60 使用独立的内联协议。
- 微软 [DxgkDdiEscape](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/d3dkmddi/nc-d3dkmddi-dxgkddi_escape)
  和 [ExAcquirePushLockExclusive](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exacquirepushlockexclusive)
  说明调用环境和临界区。Khronos [Vulkan 同步示例](https://docs.vulkan.org/guide/latest/synchronization_examples.html)
  和[管线内部表示查询](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineExecutableInternalRepresentationsKHR.html)
  用于回读屏障和编译结果。对应 Mesa 原版 `tu_pipeline.cc` 第 5218–5365 行，
  `drm-shim/README.md` 第 1–10 行和 `freedreno_noop.c` 第 183–195、320–341 行。
- [KGSL 的 GMU 状态和 OOB 释放](https://github.com/qualcomm-linux/kgsl/blob/9ae39989ab1fe8e2bbcbd5245a0dc1e353e72473/adreno_gen7_gmu.c#L618-L674)
  第 618–674、739–749、2294–2355 行。[上电依据](POWER.md#对照资料)列有板级参考。
  同 SoC 的 UniXNU-pong `ffdad78` 的板级配置、用户态说明第 23、70、94 行、
  构建和迁移记录中没有找到同类 Windows 驱动实现。
