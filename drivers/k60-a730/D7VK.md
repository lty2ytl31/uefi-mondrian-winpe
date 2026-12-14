# 在 K60 WinPE 中使用 D7VK 2.5

**当前已完成电脑端构建与模拟测试。K60 的硬件渲染仍未验证。**

D7VK 把 Direct3D 3、5、6、7 即时模式调用转换为 Vulkan。应用通过
`ddraw.dll` 进入 D7VK，其内部包含一份修改过的 D3D9 后端。
这条路径不依赖 `compat/d3d9.dll`。旧程序使用的纯二维 DirectDraw
仍会交给 Windows。保留模式不在 D7VK 的支持范围内。

## 选择组件

新版单文件图形工具提供「导出组件」。单独的 `K60-D7VK-2.5.zip`
也包含相同的 `d7vk` 目录。两者都不会安装显示驱动。

| 目标应用 | 使用的目录 | 入口 |
| --- | --- | --- |
| x86 32 位 Direct3D 3、5、6、7 | `d7vk/x86/` | `ddraw.dll` 和同目录的 `vulkan-1.dll` |
| 原生 ARM64 Direct3D 3、5、6、7 | `d7vk/arm64/` | `ddraw.dll` 和同目录的 `vulkan-1.dll` |
| ARM64 Direct3D 8、9、10、11 | 图形工具的 `compat/` | 现有 DXVK 组件 |
| WDDM Direct3D 11、12 | 图形工具的导出根目录 | 独立的用户态驱动开发组件 |

选目录时以目标 EXE 的架构为准。常见老游戏是 32 位 x86 程序。
在 Linux 可用 `file game.exe` 查看文件头。此包没有 x64、ARM64EC、
ARM32 或 16 位组件。

只在应用副本中测试。确认应用目录没有同名文件后，将所选目录中的两个 DLL
放在应用 EXE 旁边。已有同名文件时先保留原有环境。不要复制进 Windows
系统目录、检测程序目录或另一个架构目录。撤回时只需移除新放入的两个文件。
部分旧程序按序号导入。此移植保留上游导出表，未保证与每一版系统 DLL 的
序号一致。例如本次 PE 的 `DirectDrawCreate` 为 8，D7VK 为 9。

原版 BYDJ PE V4.0.3 同时包含 ARM64 和 x86 系统 DirectDraw，此 WIM 中没有
系统 Vulkan 加载器。两个目录各自包含匹配的 Khronos 加载器。应用还需要
能在该进程内工作的 Vulkan ICD、所需设备特性和可用的呈现路径。
32 位应用还依赖可工作的 x86 运行环境。现有 ARM64 Turnip 组件不能直接当成
32 位进程的 ICD。手机上的固件、KMDF 和 WDDM 路径仍未达到可渲染状态。
上游以 Wine/Linux 为主要目标，未测试 Windows。

## 独立构建

从仓库根目录运行。在 Linux x86-64 上使用 Python 3.13、pefile、
Unicorn 2.1、Meson 1.7、Ninja、CMake 3.31、glslang、pkg-config 和
可用的本机 C/C++ 工具链。准备脚本校验 LLVM-MinGW 20261202 的归档，
构建脚本按 [D7VK 固定输入](d7vk.lock) 和 [加载器固定输入](runtime.lock)
校验源码。首次下载需要网络。再次构建会使用工作目录内的缓存。

```bash
set -eu
d="$PWD/drivers/k60-a730"
work="$PWD/out/winpe-performance/k60-a730/d7vk"
python3 "$d/prepare.py" "$work" --d7vk
JOBS=6 bash "$d/runtime.sh" "$work" d7vk
python3 "$d/portable/legacy.py" "$work"
(cd "$work" && sha256sum -c K60-D7VK-2.5.zip.sha256)
```

独立包无需 SDK、WDK、手机固件或 PE 文件。生成归档时保留同一次链接的
未剥离符号文件。测试读取方法地址并逐字节核对交付 DLL 中的有效代码。
需要核对 PE 导入时，安装 wimlib，并用自己的原版 WIM 执行以下命令。
WIM 仅用于提取参考文件，系统 DLL 不随包发布。

```bash
wim="$PWD/out/bydj-pe-v4.0.3/media/sources/boot.wim"
python3 "$d/prepare.py" "$work" "$wim" --d7vk
python3 "$d/tests/imports.py" "$work" --d7vk arm64
python3 "$d/tests/imports.py" "$work" --d7vk x86
```

完整图形工具另需[两份原开发包和检测工具构建环境](README.md#构建与验证)。
图形工具只在导出时解压这些兼容库。检测流程只释放两个原有检测文件。
单文件内核安装器的 SYS、INF、CAT 和证书不含 D7VK。

## 2026-12-14 离线结果

| 项目 | ARM64 | x86 |
| --- | ---: | ---: |
| D7VK 静态及延迟导入 | 258/258 | 257/257 |
| Vulkan 加载器静态及延迟导入 | 88/88 | 89/89 |
| 系统 DirectDraw 目标函数 | 10/10 | 10/10 |
| 上游导出名称和序号 | 21/21 | 21/21 |
| Direct3D 6、7 纹理和采样器状态调用 | 58/58 | 58/58 |

[入口和状态测试](tests/d7vk.py) 在 Unicorn 内执行两种架构的成品机器码。
每种架构还验证 6 次错误参数、10 个转发入口各两次，以及加载到自身时的释放。
模拟 D3D9 设备接收状态设置与读取，覆盖颜色、透明度、U/V 寻址和滤镜枚举转换。
这些测试没有执行完整 Windows 进程启动、真实 Vulkan 设备创建、绘制或呈现。
21 个导出中也有上游占位函数。导出数量不能代表完整 API 兼容性。

| 本次产物 | SHA-256 |
| --- | --- |
| `K60-D7VK-2.5.zip` | `9d8039e220ccea9ca58fa1fdf639d0d86bcf79255494ba3e644961e74d97e00b` |
| `K60-Adreno730-ARM64.exe` | `9c70bcf92685d0d2270b8e6dcb1b23a3f83027274e2db2df0aeed4edd7554fc1` |

## 依据与改动

- 固定 [D7VK v2.5](https://github.com/WinterSnowfall/d7vk/releases/tag/v2.5)
  的 `a17f6b7389ddaf5000a6a919c9040916ec7071ed`。
  [README 第 3–9 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/README.md#L3-L9)
  列出版本和模式，[第 101–112 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/README.md#L101-L112)
  说明 Windows 的部署限制。
- [DDraw 第 59–68 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/meson.build#L59-L68)
  链接 [D3D9 第 74–80 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/d3d9/meson.build#L74-L80)
  中的静态库。入口名称及序号沿用 [ddraw.def 第 1–23 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/ddraw.def#L1-L23)。
- [构建脚本](d7vk.py) 修改了上游
  [ddraw_main.cpp 第 15–78 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/ddraw_main.cpp#L15-L78)
  和 [vulkan_loader.cpp 第 12–36 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/vulkan/vulkan_loader.cpp#L12-L36)。
  系统 DirectDraw 使用绝对路径并拒绝自引用。Vulkan 仅搜索应用与系统目录。
- [ddraw_util.h 第 482–495 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/ddraw_util.h#L482-L495)
  中对未映射状态使用 `D3DSAMP_FORCE_DWORD`，同步更新
  [D3D6 第 1984–2024 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/d3d6/d3d6_device.cpp#L1984-L2024)
  与 [D3D7 第 1403–1439 行](https://github.com/WinterSnowfall/d7vk/blob/a17f6b7389ddaf5000a6a919c9040916ec7071ed/src/ddraw/d3d7/d3d7_device.cpp#L1403-L1439)
  的判定，避免把超出枚举范围的值传给编译器。
- 复查同 SoC 的 UniXNU-pong `ffdad78` 的 `board.toml`、`userland/README.md`
  第 23、70、94 行、`scripts/build-firmware.sh` 和 iPadOS 迁移笔记，未找到
  D7VK 的 WinPE 先行实现。自有脚本和测试沿用 [GPL-2.0-only](LICENSE)。
  D7VK、Vulkan 加载器及其他依赖保留各自许可，见导出目录的 `d7vk/NOTICE.txt`。
