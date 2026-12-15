# K60 原厂固件与 LineageOS 的 PAS13 交接调查

## 结论

尚未在可核对的源代码和公开 ABI 中找到跨 ExitBootServices 持续保留
PAS13、仲裁所有安全调用者并为系统互连提供最终完成证明的服务。
当前镜像没有此授权源。即使 Windows 能直接调用 SCM，也不意味着已独占。
禁止用可用性查询、初始空闲位、静态票据或测试回执代替板级承诺。

## 样本与证据范围

本地 Xiaomi Firmware Updater 国行 mondrian OS2.0.210.0.VMNCNXM。
SHA256 为 f007163c9454b3ffd4a8c7df99762658ba47cb6c2719159fd44ee46516d83d5c。
尚未核对当前手机的实际 TZ 和 HYP 版本。脚本只读 ZIP 内容。
运行 `python3 scripts/audit-k60-scm.py ARCHIVE --extractor /path/to/uefiextract`。
固件卷位于 uefi.img 偏移 4096，长度 2752512，头部校验通过。
UEFIExtract NE alpha 71 提示缺少 Volume Top File。静态清单只覆盖
已提取的 PE，不能借此排除其他固件卷、TE 映像或未公开的安全世界服务。

- tz.img 和 hyp.img 构建串均为 TZ.XF.5.18-40341-8。HYP 中可见
  PIL 加载、内存区、状态、认证和解锁诊断。字符串无法证明调用权限。
- 原厂 FV 共识别 95 个 ARM64 PE、10 个运行时驱动。ScmDxeLA、
  PILDxe 和 PILProxyDxe 的 PE Subsystem 均为 11。SCM 包含退出
  启动服务的处理程序字样。没有依据把其协议指针保留给 Windows。
  uefipil.cfg 的有效子系统编号为 1、4、12、14、18、20 和 21。
  此列表只描述该 UEFI 加载配置，不能据此否定 Windows 的 PAS13 能力。
- RscRtDxe 和 SCHandlerRtDxe 的文件 GUID 分别与 Mu_Basecore
  MdeModulePkg/Universal 下 ReportStatusCodeRouter/RuntimeDxe 和
  StatusCodeHandler/RuntimeDxe 的 INF 匹配，二者属于状态码处理。
- Silicon/Qualcomm/QcomPkg/Include/Protocol/scm_sip_interface.h
  第 575–594 行描述启动里程碑，第 826–845 行的解锁操作会停止外设，
  第 898–925、3759–3780 行的内存区查询只给出允许加载的范围。
  本次未调用上述改变状态的操作，未尝试未知 SMC 编号。

## LineageOS 交叉验证

依据 [mondrian 依赖](https://github.com/LineageOS/android_device_xiaomi_mondrian/blob/0bb28ea96d3adb7ff72064cc1428ad1520799ada/lineage.dependencies)
和 [SM8450 公共依赖](https://github.com/LineageOS/android_device_xiaomi_sm8450-common/blob/c215955d0213156c5ad8c0efa15a9bbe73824a6a/lineage.dependencies)
定位 lineage-23.2 的 Xiaomi 内核及设备树。

- [Cape GPU](https://github.com/LineageOS/android_kernel_xiaomi_sm8450-devicetrees/blob/096f783227ec4c3c4d195fb7e8a3d2a1ddee0854/qcom/cape-gpu.dtsi#L5-L68)
  标注 Adreno730v3、0x07030002、gen7-4-0。相同版本的
  cape-reserved-memory.dtsi 第 89–92 行为 ZAP 保留 0x8b91a000
  起始的 8192 字节。msm-arm-smmu-waipio.dtsi 第 68–81 行给出双 TBU。
- [KGSL ZAP](https://github.com/LineageOS/android_kernel_xiaomi_sm8450/blob/490755fcc6ccddb2fe73e66d3d76af0eda226372/drivers/gpu/msm/kgsl_util.c#L85-L180)
  使用 PAS 13。加载 MDT 后认证，卸载时执行 shutdown_retry。
  同一内核 drivers/firmware/qcom_scm-smc.c 第 26、182–184 行的
  mutex 只覆盖内核内部调用。qcom_scm.c 第 2247–2260 行的
  wait_safe_toggle 控制 SMMU 勘误开关，不返回未完成事务数。
- [Gen7 正常关闭](https://github.com/LineageOS/android_kernel_xiaomi_sm8450/blob/490755fcc6ccddb2fe73e66d3d76af0eda226372/drivers/gpu/msm/adreno_gen7_gmu.c#L2567-L2625)
  在 GMU 休眠之后停止客户端和 AXI。gen7_reg.h 第 981–986 行
  给出字偏移和掩码。BDS 使用 0x03D0F114/118，每步独立检查，
  保持仲裁停止直到平台接管。此顺序只适用于有可信所有者的正常交接，
  未更改 Windows 0.4.0.9 的故障恢复流程。
- [V500 快照](https://github.com/LineageOS/android_kernel_xiaomi_sm8450/blob/490755fcc6ccddb2fe73e66d3d76af0eda226372/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c#L645-L686)
  是局部诊断。即使两张位图均为零，下游写入的完成仍需常驻层确认。

## 测试边界

按 K60-K9GP.md 运行。新覆盖旧协议、提前停止、遗留 ACK、客户端和
AXI 各自超时、全一读数、重叠回执、复位阶段拒绝、仲裁丢失和撤销失败。
模拟器验证失败时不发布 K9GP 并请求隔离。成功路径的常驻层与 SMC
仍由电脑模型提供，不能把它们写入出厂镜像。下一项依赖是可审查的
安全侧接口或平台文档，需明确票据生命周期、其他调用者隔离、互连
写入完成语义和复位后的撤销条件。

## 常驻层候选复查

使用 python3 scripts/check-k60-pil.py ARCHIVE LINEAGE_DIR。
第二个参数指向平铺的四份同版本内核源文件。脚本核对五个 SHA256，
只检索连续可打印 ASCII 和对应双字节字符串。输出为空不能排除服务存在。

- HYP 的 gpu_ucode_set_state、pil_set_state_to_tz 和 pil_unlock_to_tz
  缺少公开的调用方隔离、所有权时限和撤销约定。TZ 的 GPUTBUInfo 和
  GPUTCUInfo 也没有给出下游完成语义。不能据此填写 Resident.Run。
- 上述 LineageOS 版本 drivers/firmware/qcom_scm.c 第 399–414 行
  的 FLUSH_FLAG_MASK 属于 CPU 下电。695–713 行重试 shutdown，
  不返回独占凭据。drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c
  第 339–354 行在 SDM845 路径关闭 wait-for-safe，不能用来等待
  SM8475 互连写入。drivers/gpu/msm/adreno.c 第 103–131 行的
  zap_loaded 是设备本地加载状态。
- 继续保持缺后端时拒绝发布。接入前需确认授权者身份、跨 EBS 排他、
  复位代次、下游完成栅栏和故障隔离的真实接口及其调用权限。

## HYP 三条路径的静态复核

同一归档 firmware-update/hyp.img 的 SHA256 为
b6b8f78583d9047faa130e75f1c3ab2cf5682f1fb2585bbbf52d81305addc434。
使用 LLVM 19 按 ELF 可执行 LOAD 段反汇编。以下位置为段内偏移，
用 ADRP 和 ADD 对照只读段的诊断字符串。无符号表，名称来自日志。
只观察文件，没有执行 HYP 或调用未知 SCM。

- 236ac–23738 中 gpu_ucode_set_state 用于非法状态日志。合法分支
  （无符号状态 0 或 1）共享处理路径，3a8ac 读取对象字段，
  随后四次寄存器写和成功返回。该段未见完成轮询或租约返回。
  不依靠名称标注寄存器功能。LineageOS gen7_reg.h 第 603–609 行
  的 SECVID 定义也不足以证明这段代码适用于当前 GPU。
- 3a9f8 经跳板进入 3c32c 的 pil_set_state_to_tz，3acc4 经跳板
  进入 3c240 的 pil_unlock_to_tz。两者分别转交两项和一项参数，
  共用调用封装并处理忙状态，上层按状态码分支。没有找到本次启动
  代次、独占期限或匹配复位阶段的互连完成回执。
- 更正前次只核对命令号的误判。对照同版本 drivers/firmware/qcom_scm.h
  第 92–111 行及 qcom_scm.c 第 480–497、671–693、746–762 行，
  set_state 的服务和命令组合匹配 BOOT_SET_REMOTE_STATE，参数数量
  与 state、id 一致。MSS reset 属于另一个服务。unlock 的组合匹配
  PIL_PAS_SHUTDOWN。编号匹配不能证明安全侧对不同调用者的处理相同。
- 仅限这三条路径。无法由此排除安全世界内部还有其他仲裁机制。
  未找到可接入 Resident.Run 的先行实现。继续拒绝空后端和仅有
  成功状态的回执。按 K60-K9GP.md 执行 ARM64 测试，覆盖一次正常
  交接以及 30 项故障，均使用模型。

## TZ 路由复核

运行 python3 scripts/check-tz-routing.py ARCHIVE LINEAGE_DIR。
固定 HYP、TZ 和 LineageOS 头文件哈希。从 HYP 两处请求构造指令
分别读取字段。公共封装在 b7f0–b7f8 组合高位标志。对原厂 TZ
检查四种标志下的小端完整编号，均无四字节对齐命中。状态请求
有一次未对齐匹配，位于重复数据中，无法建立到处理代码的引用。
短编号另有多处数字表匹配，未证实是分发表。分字段解码、运行时
注册或其他映像中的处理不会被完整常量扫描可靠捕获。

未定位可信处理函数，未证明两个请求的实际目标是 PAS13，也没有
证据表明状态修改或关闭会返回跨域租约和下游完成栅栏。
本次不注册后端，不改变 K9GP 签发条件。

## 分段分发和运行时 PAS 对象

本节更新上节仅扫描完整常量时的结论。只适用于相同 TZ 哈希。
用 python3 scripts/check-tz-dispatch.py ARCHIVE 复核。地址为 ELF
虚拟地址，函数用途根据静态数据流推断。没有执行原厂代码。

- EL3 异常分类 1c00bf98–bfb8 对两类 SMC 走公共入口，
  1c00c0c4 转入上下文处理。核心代码 1c07d42c–4450 对请求编号
  掩码后调用 1c0a5b18，并检查状态与描述符内的处理函数指针。
  未动态验证 HYP 在当前手机上必然经过此选择器。
- 1c0a6044 和 1c0a5e00 两个区间使用半字跳转表。BOOT 的
  SET_REMOTE_STATE 在前者落到默认返回，不填处理描述符。PIL 的
  SHUTDOWN 在后者填充单参数条目并指向 1c0601a8。没有证据表明
  默认返回会触发动态注册。不能排除其他路由或不同固件版本。
- 1c05d650–d6b0 遍历 19 条描述，1c05dfd4 读取外设编号，
  第四条是唯一的 13。1c05df40–dfc0 对空槽查找、初始化并保存对象。
  文件内 39 个槽起初均为零。这是运行时外设对象管理，不能据此
  推定 SMC 处理函数可动态替换或手机当前已注册 PAS13。
- 1c05e248 对编号作范围检查，空槽走固定错误返回。有对象时，
  以编号选锁，调用状态处理后释放锁。14683170–178 使用原子
  读改写，1468321c–224 在屏障之间清零。外层只归一化状态。
  这条锁的生命周期止于单次请求。未看到与冻结代次绑定的下游
  完成回执。不能用锁释放、内存屏障或关闭成功满足 Resident.Run。
  保留无提供者时拒绝签发。此前的运行时服务和跨 EBS 排他仍无先例。

## PAS13 对象生命周期与授权边界

仍使用上节哈希和核验脚本。下列地址为该版本 ELF 虚拟地址。
这是共享 PIL 路径的静态推断，不能据此断言 PAS13 实际经历每个阶段。

- 1c05df70–dfb0 在空槽时查找描述、初始化、清零相邻的两个
  32 位字段并设置回调后保存对象。1c05f9a8 在两个回调为空时
  填充默认值。PAS13 文件中的两个状态字段均为零。
- 主状态在对象内偏移 0x490。1c05e5e4 写 1，1c05e230 和
  1c05e6dc 写 2。1c05e67c–e6ac 接受 1 或 2，已为 2 时跳过
  一步。后续可写 3、4、5。不能从这些值推导调用者身份。
- 第二字段位于 0x494。1c05e7b0 请求值 2，关闭时主状态至少
  为 3 才在 1c05e3e8 请求值 0。1c05ea0c–ea1c 在下层操作成功
  后更新第二字段。1c05fab8 路径读取对象的 0xc0 和 0xc8 字段。
  这与对象资源管理一致，但没有确认具体权限和下游写入完成语义。
- 1c05e388 分支对非零状态执行额外检查，状态 5 还可能走回调。
  部分失败会提前返回，不能假定失败后已清理。成功清理路径在
  1c05e410 清零状态对并进入 1c05daec 清理对象前部。没有找到
  能跨调用绑定所有者和冻结代次的接口。不能用状态 5、回到 0、
  回调返回成功或本地锁释放替代独占和排空证明。

## 默认回调与区间操作

复用 check-tz-dispatch.py 和上节样本。以下判断以文件初始值为条件，
没有读过运行时对象。函数名和用途均按静态控制流推断。

- PAS13 描述中两个回调指针初始为零。1c05f9a8 的默认选择分别为
  1c05f9e0 和 1c05fa90。1c05effc 与 1c05f4dc 调用同一跳板，
  跳板无条件转移，紧随其后的屏障不能计作回调的完成确认。
  初始选择字段为 0 和 2。第一回调清零两个输出并选择第一条查询
  路径，第二回调转交参数。两者均调用 1c06a1bc。没有确定它们
  提供跨域独占、互连排空或可信票据。
- 1c05fab8 读取相邻状态和区间。描述字节 0x45c 初始为零，
  在该值下 1c05fb18 跳到成功返回路径，不执行 1c05fbe8 的
  区间操作。上层仍可在 1c05ea1c 更新第二状态。不能据此断言
  运行期从未发生内存交接。另一路 1c05f814 会检查另一对边界，
  非空时可以在 1c05f89c 调用相同的区间处理函数。
- 对照 LineageOS 同版本 drivers/firmware/qcom_scm.c:1319–1387，
  区间和权限列表的布局与内存重分配相符。仅凭布局不能确定调用
  语义。即使区间权限变更成功，也未证明 PAS13 排他或写入完成。
  未找到可提供独立在线复核的原厂后端。
