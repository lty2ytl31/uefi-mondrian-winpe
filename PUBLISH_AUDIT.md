# 源码发布审计

**结论为通过，检测到 0 项违规。** 本报告随首次提交发布。范围包含工作树的全部文件（含被忽略和未跟踪项），以及 main 初始提交对应的 Git 暂存树。单独排除根目录 `.git/` 的内部元数据。体积按文件原始字节相加，不含目录块和 Git 对象库。

| 项目 | 结果 |
|---|---|
| 发布文件 | 471 份，共 3,302,595 字节，含本报告与 SHA256SUMS |
| 最大文件 | `Silicon/Qualcomm/QcomPkg/Include/Protocol/scm_sip_interface.h`，190,764 字节 |
| 超过 1 MiB | 0 |
| 禁止的文件扩展名、缓存目录、链接、特殊文件、子模块 | 0 |
| 非 UTF-8/ASCII、二进制控制字符或已知文件魔数 | 0 |
| 微软、高通、小米闭源二进制、固件、镜像、ISO、WIM | 0 个检出 |
| 私钥、证书、授权凭据、Token、个人邮箱、开发机敏感路径 | 0 个检出 |
| Python / Shell | 68 份 Python 语法解析、8 份 Bash 语法检查通过 |
| 工作树与 Git 暂存区 | 路径、文件类型、可执行位、逐文件 Git blob ID 完全一致 |

## 内容复核

- 盘点修订版关键文件 14/14 通过 `tools/inventory-source.sha256`。历史构建日志中的 51 个平台与芯片 INF 全部存在。20 个 Mu 覆盖源码和 16 个 K60Ufs 文件与对应修订版逐字节一致。完整 Mu 及通用依赖需另行装配。
- `inventory.patch` 与 `dual-capacity.patch` 分别涉及 14 和 11 个路径。两份补丁与历史补丁字节一致，在临时副本逆向还原后重新应用，输出与发布文件一致。盘点补丁还原后的文件内容及增删状态与双容量父版吻合。
- 保留 Stage 2.1、2.2、Elish 和 2.3 四份中文报告以及复现脚本。统一外部输入路径，移除依赖原工作区的基线脚本。只提供选取的文本证据与摘要，不含原系统模块、完整反汇编、实验 AML 或内存转储。
- 排除含证书数组的 Secure Boot 头、策略文件、未启用的 UFP 固件描述、内嵌机器码头、引导图和 DTB。公开构建入口仅支持关闭 Secure Boot。保留第三方署名与许可，移除不必要的个人联系地址。

## 检测方法与复核

`tools/audit-public.py` 采用文本扩展名白名单及危险后缀拒绝规则，检查 ELF、MZ/PE、ZIP、WIM、Android boot、DTB、FV、ISO、DER/PKCS#12、PVK 等文件特征，扫描 PEM、SSH、嵌入字节串、长 Base64、带凭据的 URL、授权头、常见服务令牌、个人路径与邮箱。另用 `file --mime-encoding` 独立检查字符编码。

人工复核的三处赋值为 `research/wifi-stage2-1-research/dma.py` 的模拟地址、`scripts/test-winpe-ddr16.py` 的缓冲区偏移及 DSI 面板参数。扫描器只按这三条完整语句及对应文件识别误报。其余关键词涉及 UEFI 异步 I/O 令牌、按键、加密 API、测试占位符、扫描规则以及本地签名文件名，未发现实际凭据。提交身份使用 GitHub 隐私地址，仓库不继承上游历史和远端设置。

以下命令供干净克隆复核。SHA256SUMS 覆盖除自身外的全部发布文件。

```bash
sha256sum -c --quiet SHA256SUMS
sha256sum -c --quiet tools/inventory-source.sha256
python3 -B tools/audit-public.py --tree HEAD
git fsck --full
```

本次审计限于源码发布内容与静态一致性。没有构建固件、重跑 Windows 内核回放或操作设备。历史实机与离线结果的适用范围见 README。静态检测无法证明所有潜在秘密或第三方授权问题均不存在。
