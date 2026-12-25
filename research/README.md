# Wi-Fi 离线研究复现

| 阶段 | 报告 | 公开证据 |
|---|---|---|
| 2.1 | [原生 SMMUv2 与 S1 对照](wifi-stage2-1-research/RESULTS.md) | [19 个场景摘要](wifi-stage2-1-research/evidence/verification.txt)、[写轨迹矩阵](wifi-stage2-1-research/evidence/matrix.tsv) |
| 2.2 | [接口与策略](wifi-stage2-2-research/STAGE2_2_REPORT.md)、[Elish 源码核验](wifi-stage2-2-research/ELISH_SOURCE_AUDIT.md) | [策略、DMA 和 IRQ 对照](wifi-stage2-2-research/evidence/) |
| 2.3 | [原版驱动接入裁定](wifi-stage2-3-research/STAGE2_3_REPORT.md) | [覆盖统计](wifi-stage2-3-research/evidence/coverage.txt)、[调用点和地址证据](wifi-stage2-3-research/evidence/) |

报告中的 `logs/`、`tables/` 是原实验或复现时生成的路径。公开版本仅保留 `evidence/` 的文本摘要，未发布原始反汇编、PDB、系统组件、临时内存表或旧的本机基线检查器。各目录的 `evidence/INPUTS.txt` 是外部输入的历史 SHA-256，固件镜像、Arm 手册和 arm-smmu.h 在 2.1 中仅作参考。根目录的 `SHA256SUMS` 用于核对公开文件。

## 外部输入

在仓库外准备合法取得的只读材料，把 `K60_RESEARCH_INPUTS` 设为该目录的绝对路径。按阶段选取所需文件，大小写和目录以 [env.sh](env.sh) 和 [check_inputs.py](check_inputs.py) 为准。

- `exports/` 放 Windows ARM64 的 ntoskrnl.exe、hal.dll、pci.sys、ndis.sys 和 netadaptercx.sys。`symbols/` 放对应的 ntkrnlmp.pdb.txt、pci.pdb.txt 公共符号文本，2.2 还需要本地 GIC-600 手册文本 gic600.txt。
- 2.1/2.2 还使用 `inventory/acpi/APIC.aml`、`Kailua/IORT.aml`、`Kailua/CSRT.aml` 和 `mondrian-stock.dts`。2.2 可选 `refs/unpack/` 下的 Qualcomm IOMMU 驱动用于导入比较。
- 2.2/2.3 使用 `qcwlan8280/` 下的原版 SYS 和 INF、`Include/wdf/kmdf/1.33/` 和 `Include/10.0.28000.0/km/` 下的 WDK 头。2.3 默认从 `windows.iso` 提取 Index 3 的 WDF 和对照文件，可用 `K60_WINDOWS_ISO` 指定其他本地路径。需为临时 WIM 和日志留足空间。

在独立的分析副本中使用 Python 3.11+、pefile、Unicorn、LLVM 19、ACPICA、7z 和 wimlib。不要开启 Python 优化，测试依赖 assert。输入摘要不匹配时先检查版本和符号文本格式。

```bash
bash research/wifi-stage2-1-research/run.sh
bash research/wifi-stage2-2-research/run.sh
bash research/wifi-stage2-3-research/run.sh
```

每个阶段都在自己的目录中生成临时文件。结果包含预期失败和反事实模式，只能用于验证指定输入下的分支行为。不要将实验表装入固件或将本地分析副本作为发布目录。
