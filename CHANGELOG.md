# NX510J Linux 4.4.302 升级日志

> 本文件是持续更新的工程日志。目标不是只记录“做了什么”，而是保留每轮假设、证据、失败原因、已排除方向和回滚点，避免后续重复试错。

## 项目约束

- 设备：Nubia Z9 Max NX510J，SoC MSM8994。
- 用户空间：官方 V4.01 / Android 5.1。
- 目标内核：Linux 4.4.302。
- 稳定基线：项目分支 `v3.11`，提交 `8c9b1d80f6b06db7188219e91380a72892e13286`。
- 开发分支：`v4.4.302`。
- 唯一开发工作区：`/mnt/software/nx510j-workspace`。
- 当前源码 worktree：`/mnt/software/nx510j-workspace/NX510J_5.1_kernel-v4.4.302`。
- 构建输出必须放在 `/mnt/software/nx510j-workspace` 内。
- 不向 Mac 同步源码、补丁或编译产物。
- 刷机失败时先通过 OrangeFox 收集 pstore，再修改代码。
- 恢复 3.11 只能作为救机手段，不算完成 4.4.302。

## 2026-07-22：迁移到新工作区

### 已完成

1. 从最新 `origin/v3.11` 创建本地分支 `v4.4.302`。
2. 为保护原目录，在同一工作区创建独立 worktree：
   `/mnt/software/nx510j-workspace/NX510J_5.1_kernel-v4.4.302`。
3. 官方 upstream tag：
   - tag object：`d95d95c39b5d6629ff57efa48301464b73c018dd`
   - peeled commit：`a09b2d8f61ea0e9ae735c400399b97966a9418d6`
4. 找回旧工作区 `/home/john/nx510j-workspace/NX510J_5.1_kernel` 中尚未推送的 4.4.302 历史。
5. 核实旧 4.4.302 分支与新 `v3.11` 的共同祖先就是 `8c9b1d80f6b`，可以严格 fast-forward，不是无关历史拼接。
6. 将旧分支提交链迁入服务器新工作区，并 fast-forward 到：
   `0d4e712f423e6b9898d6e057448e05d9e9838ca8`。
7. 将 v29-v58 阶段尚未提交的 11 个跟踪文件修改迁入新 worktree。

### 已迁入的主提交

```text
36169fa7569e Merge Linux v3.12 into NX510J vendor kernel
cd87e1fdb4ef core: re-pair vendor APIs after Linux v3.12 merge
e053cc34dc34 core: restore v3.11 cgroup stack pairing after v3.12 merge
e12a7bd57129 build: make Linux 3.12 compile clean for msm8994-perf
a1854f5c919a Merge Linux v4.4.302 into NX510J vendor kernel
0d338e730402 build: make Linux 4.4.302 compile for msm8994-perf
930b30bfdf29 nx510j: 4.4.302 diagnostic boot profile (binder + pstore)
0d4e712f423e nx510j: early breadcrumbs + disable EFI stub path for 4.4 aboot
```

### 工作区迁移注意点

- `/mnt/software` 是 NTFS/FUSE，展开约 48,000 个文件和完整 status 扫描明显慢于 ext4。
- 长时间 Git checkout/merge 必须放到服务器后台并监控 PID；客户端一次命令超时不代表服务器进程已退出。
- 不能看到 `index.lock` 就直接删除。先用 `ps`、`lsof`、`fuser` 判断是否仍有真实 Git 进程持有。
- 迁移不可变 pack 时，必须先复制成临时名称，完成后先放置 `.pack`、最后原子放置 `.idx`，避免 Git 读取半截 pack。
- 本次曾发现旧 fetch 子进程在父进程结束后仍存活；取消下载时必须同时检查 `git fetch`、`ssh git-upload-pack`、`pack-objects` 和 `index-pack`。
- 不要在 NTFS/FUSE 上频繁执行递归 `find` 或全量 `git status` 作为进度条；优先看进程 `/proc/<pid>/io` 和明确的日志文件。

## 4.4.302 合并策略

- 先把 3.11 合到 3.12，解决一个版本窗口的核心 API。
- 再从可编译的 3.12 厂商树合入官方 4.4.302。
- 保留 NX510J/MSM8994 厂商硬件接口和 Android 5.1 ABI，不能因为 core 升级就盲目接受上游通用驱动。
- “编译通过”与“设备可启动”分开验收：先保证 Image/模块/boot 打包可复现，再通过 pstore 做真机 bring-up。
- 对 GPU、SDHCI、音频、相机、Wi-Fi 等依赖闭源 HAL 的子系统，优先移植 3.11 已验证厂商驱动到 4.4 API。

## 已完成的 4.4 bring-up 阶段

| 阶段 | 结果与结论 |
| --- | --- |
| v16 | `start_kernel` 已运行；SDHCI 因 compatible 不匹配未绑定 |
| v29 | 添加 `qcom,sdhci-msm` compatible 后开始 probe |
| v30 | 去除 stock DT 中不兼容的 pinctrl 属性，越过 pinctrl defer |
| v31 | 尝试 stock/mainline clock name 配对，仍遇到 clock provider defer |
| v32 | optional clock + GCC CBCR 旁路，进入 probe 深处 |
| v34 | 临时禁用第二 SD slot，减少变量 |
| v36 | 保留 bootloader RCG 配置和 apps CBCR |
| v38 | CORE_SW_RST 与 FF_CLK_SW_RST_DIS 路径可执行 |
| v39 | 跳过会挂死的 SDHCI_RESET_ALL，mmc0 可以注册 |
| v40 | 不触碰无 regulator 情况下的 CORE power，形成稳定 Logo 基线 |
| v46 | 0 Hz clamp 到 400 kHz，禁用 ADMA，PIO 模式 |
| v47 | CMD0 成功；CMD1 始终 `-110`，首次证明 eMMC 没有返回 OCR |
| v52 | power 固定为 ON；CMD13 多个 RCA 均超时 |
| v55 | 重置 CORE_POWER 和 POWER_CONTROL 后，CMD0 仍成功、CMD1 仍超时 |
| v56 | 启用 PAD_PWR_SWITCH_EN 和 HC_MODE，结果不变 |
| v57 | 保留 bootloader power 状态，结果仍是 CMD0=0、CMD1=-110 |
| v58 | 增加 GPLL4/APCS 状态探针；pstore 被大量 Invalid vdd/WARN 冲刷，核心阻塞未变 |

## 当前能证明的事实

- 4.4.302 Image 能被 aboot 接受并进入 `start_kernel`。
- 早期 breadcrumb 和 ramoops/pstore 可工作。
- `sdhci-msm` compatible 已匹配。
- mmc0 host 已注册，Host Version 和 MCI Version 可读取。
- CMD0 是广播命令，返回 0 只能证明 host 发命令路径没有立即报错。
- CMD1 返回 `-ETIMEDOUT` 且 OCR 为 0，说明 eMMC 没有在总线上响应。
- 同一硬件用 OrangeFox 3.10 能正常看到 `mmcblk0`，硬件本身不是当前首要嫌疑。
- 没有 mmcblk 导致 `/system` 无法挂载；之后 healthd 等异常是次生故障。
- 当前日志目录：`/home/john/diagnostics/nx510j-v58-gpll4-20260722-011053`。
- 当前已知回滚镜像：
  - `boot-NX510J-V4.01-linux-4.4.302-adbdiag-v46-clk-clamp.img`
  - `boot-NX510J-V4.01-linux-4.4.302-adbdiag-v52-pin-power.img`
  - `boot-NX510J-V4.01-linux-4.4.302-adbdiag-v57-no-touch.img`
  - `boot-NX510J-V4.01-linux-4.4.302-adbdiag-v58-gpll4-dump.img`

## 当前路线为何需要调整

4.4 合并时采用了 upstream 精简版 `drivers/mmc/host/sdhci-msm.c`：

- 4.4 合并后的原文件约 598 行；
- 加入 v29-v58 workaround 后约 1297 行；
- 3.11 已知正常的 Qualcomm 厂商版本约 3888 行。

精简驱动缺少大量 MSM8994 厂商电源、clock、bus vote、regulator、pwr_irq、DLL/CDC、HS200/HS400 和 DT 解析状态机。继续逐寄存器猜测已经投入 v29-v58 多轮，仍停在 CMD1。

### 下一条主线

1. 先把 v58 现状提交为明确回滚点。
2. 从 `v3.11` 恢复完整 Qualcomm `sdhci-msm.c`。
3. 只适配 Linux 4.4 的 MMC/SDHCI/core API，不改变已验证的 MSM8994 硬件序列。
4. 先单独编译 `drivers/mmc/host/sdhci-msm.o`，逐项处理接口错误。
5. 完成全量 Image 编译和 boot 打包。
6. 等手机连接后刷入新实验镜像，先收集 pstore，再决定下一步。

## 已排除或不应重复的方向

- 不再直接使用其他设备的整棵 4.4 kernel。
- 不把“能看到 Logo”当作启动成功。
- 不继续把 CMD0=0 当作 eMMC 已响应。
- 不通过伪造 vermagic/module_layout 复用旧内核模块。
- 不在 recovery 中用 `dd /dev/mem`，该操作已导致 Oops。
- 不在没有日志证据时同时修改 clock、power、pinctrl 和 MMC core。
- 不把 recovery 的 fstab/mount 错误当作 system kernel 根因。
- 不在没有真实持有进程检查前删除 Git lock。
- 不在 Mac 上开发、编译或保存本项目的新产物。
- 不将恢复 3.11 视为 4.4.302 完成。

## 构建约定

工具链：

```text
/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android-
```

新的输出目录：

```text
/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302
```

基础命令：

```sh
make O=/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302 \
  ARCH=arm64 \
  CROSS_COMPILE=/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android- \
  msm8994-perf_defconfig

make -j2 O=/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302 \
  ARCH=arm64 \
  CROSS_COMPILE=/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android- \
  Image
```

每次构建必须记录：

- Git HEAD 和工作树 diff；
- 完整命令、退出码、耗时；
- `.config` SHA-256；
- `Image`、模块和 boot image SHA-256；
- 编译日志路径；
- boot 模板、kernel slot 大小、page size、dtb 来源；
- 真机日志目录及对应镜像编号。

## 每轮实验记录模板

```text
### vNN - 简短标题

基线提交：
工作树差异：
假设：
只修改了：
构建日志：
Image SHA-256：
boot SHA-256：
刷写时间：
启动现象：
pstore/日志路径：
证据：
结论：
已排除：
回滚镜像：
下一步：
```

## 完成标准

在手机重新连接前，本阶段必须至少满足：

- `v4.4.302` 分支历史完整且工作树可解释；
- 所有冲突均解决，无 conflict marker；
- NX510J defconfig 成功生成；
- `Image` 全量编译成功；
- 所需内置/外部模块成功编译；
- boot image 使用已验证 V4.01 结构成功打包；
- 对 Image、config、boot 和日志生成 SHA-256；
- 本文件记录构建结果、未验证项和下一次真机测试步骤。

“能正常启动 Android”只有在手机连接后的真机测试才能证明；在此之前不得把编译/打包成功表述为启动成功。

## 2026-07-22：恢复完整 Qualcomm SDHCI 驱动

### 决策背景

- 4.4 合并后采用的上游 `sdhci-msm.c` 只有约 598 行；v29-v58 逐项补丁后已增长到约 1297 行，但 eMMC 的 CMD1 始终超时（`-110`）。
- `origin/v3.11` 中经过 NX510J 验证的 Qualcomm 下游驱动约 3888 行，包含 MSM8994 所需的电源 IRQ、regulator、时钟、bus vote、DLL/CDC 和调谐状态机。
- 因此先以提交 `973f1804e2c9` 保存 v58 薄驱动现场，再把完整 3.11 驱动恢复到 4.4 分支进行 API 适配。这样可以随时回滚并比较，不覆盖此前实验。

### 第一次单对象编译（pass1）

- 日志：`/mnt/software/nx510j-workspace/build-sdhci-vendor-pass1.log`
- 结果：失败，共 65 个编译错误，但可归并为 6 类：下游 quirk/cap 位、MMC 字段改名、PM QoS、GPIO/runtime-PM API、轮询 API、下游 SDHCI ops 回调。
- 关键陷阱：3.11 下游 `quirks2` 的 bit 4-15 与 4.4 上游已有定义发生语义冲突，绝不能把旧数值直接复制到 4.4 头文件；否则能够编译，却会静默启用错误硬件行为。
- 关键判断：`check_power_status` 不是可随意删除的调试回调。它等待 `CORE_PWRCTL_*` IRQ 完成 regulator/引脚/IO 电平切换，直接关系到 eMMC 能否响应 CMD1。

### 第二次单对象编译（pass2）

- 日志：`/mnt/software/nx510j-workspace/build-sdhci-vendor-pass2.log`
- 结果：成功生成 `drivers/mmc/host/sdhci-msm.o`（374752 bytes），无编译错误。
- 启动关键适配：在 4.4 `sdhci_ops` 中重新引入 `check_power_status`，并在总线开/关及 3.3V/1.8V 切换点调用；保留 Qualcomm 原始电源 IRQ 和时钟状态机。
- 机械 API 适配：`cmd_timeout_ms` 改为 `busy_timeout`；`raw_drive_strength` 改为 `raw_driver_strength`；`readl_poll_timeout_noirq` 改为 atomic 版本；`execute_tuning` 映射到 `platform_execute_tuning`；`sdhci_pltfm_init` 增加 private-size 参数。
- 非启动功能处理：移除已不存在的 CPU-affinity PM QoS 接口；card-detect GPIO 按 4.4 devm 生命周期处理；旧版无对应语义的 quirk/cap 明确设为 no-op，待真机基本 I/O 成功后再逐项恢复。
- 当前限制：本次只证明完整 Qualcomm 驱动对象可编译，尚未证明 SDHCI 核心对象、整核、链接和真机启动成功。

### 后续顺序

1. 编译修改后的 `sdhci.o`，确认核心回调接线正确。
2. 全量编译 `Image` 并处理链接期问题。
3. 审核配置和必要模块，按 V4.01 已验证布局打包 boot image。
4. 记录所有 SHA-256；手机连接后先备份当前可恢复镜像，再刷写测试并采集 pstore/串口级早期日志。

## 2026-07-22：整核构建、MPM 取舍与 v59 打包

### 构建结果

- SDHCI 核心对象：`build-sdhci-core-pass1.log`，成功生成 `sdhci.o`。
- 完整 Qualcomm 驱动 pass2：`build-sdhci-vendor-pass2.log`，成功生成 `sdhci-msm.o`。
- 高并发首轮：出现多个互不相关的随机 `Bus error` 及 `.tmp_*.ver`/`.o` 丢失；这不是源码冲突。现场同时有 Android `repo sync -j8` 占用同一磁盘，停止未授权同步并降低到 `-j2` 后未复现。
- 低并发续编（`-j2`）：成功越过此前失败对象并到达 `vmlinux`，随后暴露 MPM 链接/编译兼容问题。
- 全量 pass3（`-j2`）：`build-4.4.302-full-pass3.log`，Image 退出码 0。第一次 modules 虽返回 0，但只生成 5 个 `.ko`；审计发现 `drivers/Makefile` 没有进入 `gud/`，不能据退出码误判为完整。
- 接回 Trustonic 所需 SCM 后，全量 pass4 Image 退出码 0；modules pass5 退出码 0。
- pass5 最终生成 7 个模块，包括 `mcDrvModule.ko` 与 `mcKernelApi.ko`。
- 恢复 `gud/` 后修复 MobiCore 的 4.4 `get_user_pages(FOLL_WRITE, ...)` 签名，并删除破坏可重复构建的 `__TIMESTAMP__`。
- MobiCore modpost 又揭示 vendor SCM 未接入及 `__dma_flush_range` 未导出；修复后 `Module.symvers` 明确包含 `scm_call`、`scm_call2`、`is_scm_armv8`、`__dma_flush_range`。
- 全量 pass4 + modules pass5：`build-4.4.302-full-pass4.log`，Image 退出码 0，modules 退出码 0，实际生成 7 个 `.ko`。
- 结论：本工作区推荐最多 `-j2`；禁止多个 Kbuild 同时写同一个 `O=` 目录。每次重试前必须用 `ps` 确认没有遗留 make 进程。

### MPM 阶段性处理

- `MSM_RPM_SMD` 曾强制选择 `MSM_MPM_OF`，但 3.11 MPM 源码依赖 4.4 已删除或改变的 IRQ/GIC 接口。
- RPM/SMD 和 SCM 是启动关键功能，保持 `CONFIG_MSM_RPM_SMD=y`、`CONFIG_MSM_SCM=y`；MPM 只负责系统深睡唤醒，本阶段解除强制选择并设置 `# CONFIG_MSM_MPM_OF is not set`。
- SDHCI 的 DAT1 MPM 唤醒钩子显式 no-op，不参与不可移除 eMMC 的上电、CMD0/CMD1 或普通块设备 I/O。
- 后续若恢复 suspend/deep idle，必须整体移植并专项验证 MPM，不能把“源码可编译”写成“休眠已可用”。

### SCM 与 Trustonic/MobiCore

- NX510J 配置将 `MOBICORE_SUPPORT` 和 `MOBICORE_API` 设为模块，但 4.4 顶层 `drivers/Makefile` 曾漏掉 `gud/`，导致早期 modules 成功实际上只覆盖 5 个普通模块。
- 恢复 `gud/` 后，MobiCore 源码需要把旧 `get_user_pages(..., write, force, ...)` 调用适配为 4.4 的 `FOLL_WRITE` 形式。
- MODPOST 随后发现 `scm_call`、`scm_call2`、`is_scm_armv8` 与 `__dma_flush_range` 不在当时的最终内核导出表；根因不是缺少 `EXPORT_SYMBOL`，而是 `CONFIG_ARCH_QCOM` 关闭时 vendor SCM 对象未接入 `drivers/soc/Makefile`。
- 按 `CONFIG_MSM_SCM=y` 接回 `scm.o`、`scm-boot.o`、`scm-mpu.o` 后重新链接 Image；最终 `vmlinux` 中已确认 4 个 `__ksymtab_*` 条目存在，MobiCore 两个模块通过 MODPOST 和最终链接。
- `mpm-of.c` 中保留了 4.4 API groundwork（pending IRQ 改为 `generic_handle_irq`、devm 映射 API 更新、移除已不存在的 `gic_arch_extn`），但 `CONFIG_MSM_MPM_OF` 仍关闭，未宣称其运行可用。

- MPM groundwork 将旧 `irq_set_pending/check_irq_resend` 改为 `generic_handle_irq`，更新 devm 映射 API，并移除 4.4 不再提供的 `gic_arch_extn`。
- 这些改动随源码保留，但最终配置关闭 MPM，因此未进入最终 Image；深睡/GIC 全局唤醒仍需单独移植和真机专项验证。
- 同类根因还影响 vendor SCM：显式把 `CONFIG_MSM_SCM` 对应的 `scm.o/scm-boot.o/scm-mpu.o` 接入 `ARCH_MSM`，并导出 MobiCore 模块所需的 `__dma_flush_range`。
- 最终干净构建配置 SHA-256：`6331674d904974d04d81d0b02cf83103fb758d82fc92aff403e540b927658cd8`。

### 最终产物

- `Image`：`/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302/arch/arm64/boot/Image`
  - SHA-256：`4f6c4615a455343a8a60f3e8106947a199389bf08e337753811d1f8634d24639`
- `vmlinux` SHA-256：`9a5d073ab602533b7d8f08ecc835e96cdd76f857d904c2113cfc7afecef3f31d`
- boot image：`/mnt/software/nx510j-workspace/boot-NX510J-V4.01-linux-4.4.302-v59-final.img`
  - 大小：26304512 bytes
  - SHA-256：`39c814b78b14ae96917703951e34d5783f58a4039a08caeda525639ba1f060a8`
  - 必须以 v58 为模板；header 前 4096 字节一致，ramdisk/second/DT tail 从偏移 24104960 起一致。
- 7 个模块：`mcDrvModule.ko`、`mcKernelApi.ko`、`evbug.ko`、`gspca_main.ko`、`mmc_test.ko`、`spidev.ko`、`br_netfilter.ko`。
  - `mcDrvModule.ko`：`bbe447ef33ac6d115d4a79699d95bd0d19d4827c4633af39a5472f832a4e944c`
  - `mcKernelApi.ko`：`20c522c182572bab68b9349c77e0f8c4efdb46f969e3ae9cc64ed19340f055e6`
  - `evbug.ko`：`f313eff07244f394bc514d990e080f82508288db7a6ae564e1b13fd060a944f4`
  - `gspca_main.ko`：`81aee20f063eb7adc55b313604cee72a31560609ceeb6c4c83aa6085ce30ee7d`
  - `mmc_test.ko`：`8960a24933fb8699a9d72bd1f984a3e6db74fcb3a775d4df777cd6812104521b`
  - `spidev.ko`：`91f2eefee4d87b8cdc77e2e72910abe3c814a472a2b7941902b61bba52b4dbbd`
  - `br_netfilter.ko`：`7290ba59452f1c3b36c9b9204fe69a835e8e0f9bc82d4e54b3cf0709d7cca120`
- NX510J 两份 defconfig 与最终 `.config` 均设置 `# CONFIG_LOCALVERSION_AUTO is not set`。本次 release/vermagic 实际为 `4.4.302-perf+`；尾部 `+` 是 Linux 4.4 `scripts/setlocalversion` 在当前提交不位于 signed/annotated tag 且构建命令未显式传入 `LOCALVERSION=` 时的预期行为，不代表工作树为 dirty。7 个模块的 vermagic 均已核对一致。
- 最终构建固定 `KBUILD_BUILD_USER=nx510j`、`KBUILD_BUILD_HOST=Jarvis-Lan`、`KBUILD_BUILD_VERSION=1`、`KBUILD_BUILD_TIMESTAMP=2026-07-22T00:00:00Z`，最终 SHA-256 必须来自提交后的干净重建。
- 最终提交、config、Image、vmlinux、boot 和全部模块 SHA-256 记录在工作区 `build-v59-final.sha256`；完整输出记录在 `build-4.4.302-final.log` 与 `package-v59-final.log`。

### v59 最终封板审计

- 源码身份：`8b1d2d8b7633301a2489f4f05688dc9a5bec8e87`；其中最后一笔只固定构建身份文档，功能代码检查点为其父提交 `c2896a35574a`。
- 干净低并发构建：Image 退出码 0，modules 退出码 0；日志末尾确认 `MODPOST 7 modules`。本机 NTFS 工作盘继续限制为 `-j2`，不得让两个 Kbuild 共用同一个 `O=`。
- 最终 `Image` SHA-256：`4f6c4615a455343a8a60f3e8106947a199389bf08e337753811d1f8634d24639`；`vmlinux`：`9a5d073ab602533b7d8f08ecc835e96cdd76f857d904c2113cfc7afecef3f31d`。
- 最终 boot SHA-256：`39c814b78b14ae96917703951e34d5783f58a4039a08caeda525639ba1f060a8`，大小 26304512 bytes。
- boot 逐字节审计通过：4096-byte header 与 v58 相同；ramdisk/second/DT tail 从偏移 24104960 起与 v58 相同；写入的 9213856-byte Image 在兼容性清零偏移 16/24 后完全一致；其后到 ramdisk 的 padding 全为零。header 的旧 kernel-size 字段为 24097072 bytes，按 4096 对齐后的物理 kernel 区域为 24100864 bytes。
- 模块 SHA-256 以 `build-v59-final.sha256` 为准；逐个核验 vermagic，全部为 `4.4.302-perf+ SMP preempt mod_unload modversions aarch64`。
- 编译警告仍会提示 GCC 4.9 低于上游建议的 5.1；这是为保持 Android 5.1/NX510J 原工具链 ABI 的有意选择，不应在未完成真机启动基线前贸然切换编译器。
- 封板只代表源码、链接、模块和镜像结构通过静态验证。真机启动、eMMC、Wi-Fi、相机、Trustonic 以及 suspend/deep idle 仍属于待测项；尤其 `CONFIG_MSM_MPM_OF` 当前关闭，不能宣称深睡唤醒已修复。

### 真机验证边界

- 当前仅证明源码、Image、模块和 boot 包可重复构建；尚未证明 v59 能在 NX510J 真机启动。
- 手机连接后，先确认当前 recovery/boot 可恢复路径并备份当前 boot 分区，再刷入 v59。
- 首轮重点观察：是否越过 Nubia Logo、eMMC 是否出现 `mmcblk0`、CMD1 是否仍 `-110`、`/system` 是否可挂载。
- 若失败，保存完整启动日志/pstore，并以提交 `973f1804e2c9`（v58 薄驱动）和 `ec8716bcc8c1`（完整 Qualcomm 驱动首个检查点）作为对照，禁止继续无记录叠加试验。
## boot 镜像打包验证


- 新增 `scripts/repack-nx510j-boot.py`，只替换已验证模板中的固定 kernel slot；Android boot header、ramdisk、second 和 DT tail 必须保持逐字节一致。
- NX510J V4.01 模板使用 legacy Android boot header：page size 为 4096，kernel slot 为 24097072 字节，ramdisk 为 1618112 字节，DT tail 为 577536 字节，成品总长为 26304512 字节。
- arm64 `Image` 的 magic 必须位于偏移 56；为兼容该机 aboot，默认将 Image 偏移 16/24 的 `image_size` 和 `flags` 清零。
- v16 与 v58 的 DT tail 并不相同：对比发现有两段各 3 字节的设备树修改。因此不能用 v16 模板仅替换 Image 来复现 v58。
- 以 v58 镜像自身作为模板，再放入对应旧 Image，可逐字节复现原 v58：SHA-256 均为 `c039f2ca9696925afd434aad87567691977a2eb9955fa64211c7d54724654b6d`，`cmp` 返回 0。
- 结论：后续 v59 及其调试镜像必须以 v58 为模板，除非将那两处 DT 修改独立、可审计地脚本化；不可悄悄退回 v16 DT tail。
