# K60Ufs 0.3.0.0 与安装版 UEFI

仅适配已核验的 mondrian 512 GB 机型。LU0 必须为 124212224 个 4096 字节逻辑块。
UEFI 和 Storport 使用同一个 K60UfsLayout.h 校验外层主备 GPT、userdata
起止、内层主备 GPT、保护 MBR、卷头和封条。封条是格式和完整性检查，
不提供密码学身份认证。拒绝未知版本及混合布局。

| 封条 | 固件只读视图 | Windows 可写区 |
|---|---|---|
| K60UFS01 | 私有启动盘和单卷数据盘 | 仅 16 GiB NTFS |
| K60UFS02 | 一个含 ESP、MSR、Windows 的虚拟盘 | 仅 ESP 和 128 或 461 GiB NTFS |

## 离线预置条件

两版的地址范围重叠，不能原地换签或扩容。更新驱动和固件不会迁移已有数据。
切换前需要独立备份、回读验证、可用恢复路径，以及对目标机真实 GPT 的再次核对。
不要把布局文件当作整盘镜像。此仓库的 system 子命令只创建新普通文件。

在本目录运行以下命令，需要事先准备好两个**普通文件**。文件名仅为示例。

    python3 layout.py system esp.fat windows.ntfs new-userdata-prefix.bin --gib 461

- 文件起点对应 userdata 内部的相对块 0。虚拟系统盘从相对块 82176 开始，
  封条在前一块。程序先写内部双 GPT 和两个卷，数据同步后才写封条。
- ESP 使用 FAT32、81408 块、每扇区 4096 字节，建议每簇一扇区。
  固件从 K60BOOT 的 EFI/BOOT/BOOTAA64.EFI 进入。需要可用的 ARM64 启动器、
  Microsoft 引导目录和针对新虚拟盘与目标 Windows 分区 GUID 的 BCD。
  不得直接复用旧 PE 的 BCD。内部 MSR 为 4096 块。
- NTFS 每扇区和每簇均为 4096 字节。默认 128 GiB 为 33554432 块，卷头扇区计数为 33554431。
  选择 --gib 461 时为 120848384 块，卷头扇区计数为 120848383。其他容量均拒绝。
  461 GiB 需要匹配的双容量 UEFI 和 K60Ufs 0.3.0.0，不能使用旧版固件或驱动。
  程序检查卷头及长度，不能验证文件系统一致性、文件内容或启动配置。
  应另行离线验证文件系统、BCD 和已部署的 ARM64 系统。
- 虚拟盘磁盘 GUID 为 3b7fcdfd-83fc-4071-b47f-d6c06ba652b4，
  ESP 为 42c47a6c-0d38-4a23-9787-6b338ab7e538，
  Windows 为 ea6c54d1-4c65-4262-a6b4-ed59cfe40790。
  不要同时连接同 GUID 的克隆盘。
- 安装环境与目标系统必须分别能加载兼容的 boot-start K60Ufs 和信任链。
  正式版 Setup 若需要写分区表或格式化关键卷会失败。应使用已预置的完整布局。
  冷启动、OOBE 和更新仍需实测，未支持 DumpMode、休眠或适配器重新启动。

## 离线测试

使用 build.sh TOOLS KEYS OUT 生成测试包。在新的临时目录 WORK 中运行
tests/versioned.py WORK OUT/package/K60Ufs.sys 生成两份稀疏模型并运行模拟，
再对 model1.lun 运行 tests/miniport.py 和 tests/layout_test.py。
在仓库根执行 python3 scripts/test-win11-storage.py WORK 检查固件读写过滤、
交接和两个模型的实际 ARM64 建盘函数。模型只含合成元数据。
