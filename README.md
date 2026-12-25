# Redmi K60 · mondrian 的 Windows 11 ARM64 UEFI

面向 **Redmi K60（SM8475，16 GB RAM、512 GB UFS、4 KiB 逻辑块）** 的实验性移植。实机已用 HOLD-461G、K60Ufs 0.3.0.0 和 461 GiB Windows 卷完成 Windows 11 Pro ARM64 中文版 26300.9457 的首次设置、关机和冷启动。显示、触控与 UFS 可用。**Wi-Fi 尚未打通，请勿加载原版 WLAN 驱动。**

本仓库发布源码、补丁和离线研究记录。没有可直接刷写的镜像。下表中的 SHA-256 前缀仅标识历史构建，不能用来校验自行构建的文件。

| 配置 | 历史镜像 | 验证范围 |
|---|---|---|
| HOLD-461G | `1e2ae255` | 461 GiB 实机启动基线，不向 Windows 发布 Wi-Fi PCI 总线 |
| MSI16-461G | `7f7f1d8d` | 双容量构建与离线回归。此前 BUS1/MSI16 实机探针确认 Windows 枚举 `17CB:1103` 并分配 16 条 MSI |
| MSI16-461G-SMMU-INVENTORY 修订版 | `a33774b7` | 实机显示完整盘点，3 条有效路由、0 个读错。修订了 UFS 路由可见性、回滚阻断、盘点一致性和菜单防误触 |

三种配置共用 60 Hz、暗色卡片菜单及双容量存储代码，关闭 A730、K9GP、KPRB 和 Secure Boot。盘点版首帧成功且有默认项时，5 秒无按键自动启动，按键取消计时。多页时音量键只翻页，电源键先返回选择模式。盘点本身只读，原 Wi-Fi 初始化仍有 MMIO 写入。离线成功路径的 615 次模拟写入与父版一致。

## 源码与存储边界

| 目录 | 内容 |
|---|---|
| [Platforms/Xiaomi](Platforms/Xiaomi) | `mondrian` ACPI ASL/ASLC 与 `mondrianPkg` 的 DSC、FDF、UFS、PCIe、Wi-Fi 和启动逻辑 |
| [Silicon](Silicon)、[Mu_Basecore](Mu_Basecore) | Qualcomm、Silicium 平台源码及 Mu 的 K60 覆盖文件，包括菜单和异常处理 |
| [BootShim](BootShim)、[Conf](Conf)、[Resources/Scripts](Resources/Scripts) | 引导头、EDK II 配置、Android boot v4 打包脚本 |
| [drivers/k60-ufs](drivers/k60-ufs) | Storport miniport、INF 模板、布局工具、构建与测试。`drivers/k60-a730` 只保留被引用的公共源码和测试辅助文件 |
| [patches](patches)、[tools](tools)、[scripts](scripts) | 双容量和盘点补丁、构建入口、Unicorn 测试与文本校验数据 |
| [research](research/README.md) | Wi-Fi Stage 2.1–2.3 报告、复现脚本与历史证据摘要 |

[K60UfsLayout.h](Silicon/Silicium/SiliciumPkg/Include/Library/K60UfsLayout.h) 与驱动共享 `K60UFS02` 布局。Windows NTFS 卷只接受 **128 GiB 或 461 GiB**，分别为 33,554,432 和 120,848,384 个 4 KiB 块。实机对应 LU0 的 userdata 范围为 LBA 3,115,520–124,212,216（含首尾）。UEFI 提供只读视图，驱动校验封条和主备 GPT 后只允许写入内部 ESP 与 NTFS，保护 MSR、分区表及外层 Android 区域。

**不要原地扩容或套用到其他容量的设备。** 更换布局会覆盖原数据。K60Ufs 不支持休眠，实测安装已禁用休眠和快速启动。构建 UEFI 不会自动更改 Windows 电源设置。详见[驱动说明](drivers/k60-ufs/README.md)。

## 构建与验证

这是源码覆盖包，构建需要外部输入。请为每种配置创建单独的私有工作副本，先装配依赖，再将本仓库文件按相对路径覆盖进去，尤其要保留 Mu 未修改的文件。勿在发布仓库放入外部资源、系统文件或测试身份。

| 工作区相对目录 | 历史上游与版本 |
|---|---|
| `Mu_Basecore` | [microsoft/mu_basecore](https://github.com/microsoft/mu_basecore) `6f805f26a4366fe56790130dc2f8f3e1b4c2fe28` |
| `Common/Mu` | [microsoft/mu_plus](https://github.com/microsoft/mu_plus) `b8d46c71610318e36a661819e1e3c0b8bdda413a` |
| `Common/Mu_OEM_Sample` | [microsoft/mu_oem_sample](https://github.com/microsoft/mu_oem_sample) `b70b4b7bb02c43bf9db2172dfb3ed0457e2361d6` |
| `Silicium-ACPI` | [Project-Silicium/Silicium-ACPI](https://github.com/Project-Silicium/Silicium-ACPI) `1c8bd63a7ffcaecf3c8764a6b01a11e053457543` |

Linux 环境需要已构建的 Mu BaseTools、LLVM/Clang 19、LLD、AArch64 GNU 工具链、make、ACPICA（iasl、acpiexec）、dtc、gzip、Python 3.11+、pefile 和 Unicorn。另按 [firmware-inputs.sha256](tools/firmware-inputs.sha256) 自行准备有权使用的 DTB、三份 BMP、GTDT 和上游字节数组头文件。缺少匹配输入时脚本会停止。

默认代码已经包含两个补丁。**仅在 HOLD 或 MSI16 的私有副本中**先执行 `git apply -R patches/inventory.patch`。保留 [dual-capacity.patch](patches/dual-capacity.patch) 对应的改动，否则将失去 461 GiB 支持。以下命令以盘点版为例，另外两种参数为 `hold` 和 `msi16`。

```bash
bash tools/build-uefi.sh inventory
bash tools/verify-uefi.sh inventory
```

构建输出位于 `out/<配置>/`。验证脚本使用同次构建的联编模块检查 ACPI、DDR16、PCI、写轨迹和相应菜单。盘点版对照另两份本地构建时，需要将其同名镜像分别放在 `out/hold/` 和 `out/msi16/`。提供 `out/driver/package/K60Ufs.sys` 后还可回放双容量驱动测试。缺少这些可选输入会显示 `SKIP`。

构建驱动使用 `bash drivers/k60-ufs/build.sh "$TOOLS" "$KEYS" "$NEW_OUTPUT"`。需要 WDK/SDK 10.0.28000.0 的 ARM64 头文件和库、Clang、lld-link、OpenSSL、osslsigncode、asn1crypto。`TOOLS` 下应有 `wdk/c` 与 `sdk/c`，`KEYS` 是仓库外自己的测试身份目录，输出目录必须尚不存在。本仓库不提供签名身份或现成驱动。

## SM8475 实测与 Wi-Fi 进展

盘点时 APPS SMMU v2.4 仅支持 S1，113 个 SMR、75 个 CB，未匹配流拒绝。IDR0/1/2/7 依次为 `4C017E71`、`6000004B`、`00005111`、`00000024`，sCR0 为 `00200406`。这是 UEFI 交接前的一次快照。

| 槽 | SID / MASK（十六进制） | 路由 |
|---|---|---|
| 0 | `00E0 / 0000` | UFS → CB74 |
| 3 | `2800 / 0402` | Display → CB3 |
| 4 | `1C01 / 0000` | Wi-Fi → CB5 |

- [Stage 2.1](research/wifi-stage2-1-research/RESULTS.md) 的强制接管对照会改写 UFS 和显示槽。保留现有 MSI16 配置，不发布实验 IORT/CSRT。
- [Stage 2.2](research/wifi-stage2-2-research/STAGE2_2_REPORT.md) 与 [Elish 源码核验](research/wifi-stage2-2-research/ELISH_SOURCE_AUDIT.md) 支持继续研究独立 CB5 管理。禁止全局旁路和全 RAM 恒等映射。
- [Stage 2.3](research/wifi-stage2-3-research/STAGE2_3_REPORT.md) 有 113 组离线断言通过，包含故障和反例。原版 qcwlan8280 的全部 DMA 地址来源、完成与复位撤销仍未证实。**真机 NO-GO**。

MADT Type `0x0D` 分配 INTID 800–815，消息地址 `0x17110040`，数据 `0x0320–0x032F`。分配成功不能证明物理投递。当前 CB5 没有映射 MBI 页，隐藏桥 BME 关闭。下一步只做离线 DMA 生命周期和门铃隔离验证。

## 许可与致谢

感谢 Project Silicium、EDK II/TianoCore、Microsoft Project Mu、DuoWoA、AOSP、Linux 与小米 WoA 社区。根目录 [LICENSE](LICENSE) 保留上游 BSD 两条款许可。各文件按自身版权声明、SPDX 和附带许可使用，包括 [Mu 的 BSD-2-Clause-Patent](Mu_Basecore/License.txt)、[MIT](LICENSES/MIT.txt)、[BSD-3-Clause-Clear](LICENSES/BSD-3-Clause-Clear.txt)、[GPL-2.0-only](LICENSES/GPL-2.0-only.txt) 和 [Apache-2.0](LICENSES/Apache-2.0.txt)。

不包含微软、高通或小米的闭源二进制、固件、系统介质、证书和私钥。外部输入的名称、哈希与离线分析记录仅供核对，不授予其再分发权。发布内容与验证范围见 [PUBLISH_AUDIT.md](PUBLISH_AUDIT.md)。
