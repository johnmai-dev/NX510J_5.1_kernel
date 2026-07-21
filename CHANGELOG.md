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

make -j6 O=/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302 \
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
- 全量 pass1（`-j8`）：`build-4.4.302-full-pass1.log`，退出码 2。没有 C 源码错误；出现随机 `Bus error` 及 `.tmp_*.ver` 丢失，属于 NTFS/FUSE 高并发输出不稳定。
- 低并发续编（`-j2`）：成功越过此前失败对象并到达 `vmlinux`，随后暴露 MPM 链接/编译兼容问题。
- 全量 pass3（`-j2`）：`build-4.4.302-full-pass3.log`，Image 退出码 0；modules 退出码 0。
- 结论：本工作区推荐最多 `-j2`；禁止多个 Kbuild 同时写同一个 `O=` 目录。每次重试前必须用 `ps` 确认没有遗留 make 进程。

### MPM 阶段性处理

- `MSM_RPM_SMD` 原本强制选择 `MSM_MPM_OF`。MPM 源码依赖已从 4.4 arm64 删除/改变的 `irq_set_pending`、`check_irq_resend`、`devm_request_and_ioremap` 与 `gic_arch_extn`。
- RPM/SMD 是 MSM8994 启动关键功能，保持 `CONFIG_MSM_RPM_SMD=y`；MPM 只负责系统深睡唤醒，本阶段解除强制选择并设置 `# CONFIG_MSM_MPM_OF is not set`。
- SDHCI 的 DAT1 MPM 唤醒钩子显式 no-op。它不参与不可移除 eMMC 的上电、CMD0/CMD1 或普通块设备 I/O。
- 后续若恢复 suspend/deep idle，必须整体移植 4.4 IRQ/GIC 兼容层并单独验证，不能只补链接桩函数。
- 最终构建配置 SHA-256：`345077d6302279d58f4ff45392596f932e13277689d610245555f0779aa0d35a`。

### 最终产物

- `Image`：`/mnt/software/nx510j-workspace/build-nx510j-linux-4.4.302/arch/arm64/boot/Image`
  - 大小：9213728 bytes
  - SHA-256：`8bfcfef3a17981838675686c487ee16e0ead314e483e45d96f71c3e777d65bbc`
- boot image：`/mnt/software/nx510j-workspace/boot-NX510J-V4.01-linux-4.4.302-v59-mpm-compat.img`
  - 大小：26304512 bytes
  - SHA-256：`43d21fe20f18f892864966324eaa17865e910b95720d60036d4a200aab6020a9`
- boot 审计：header 与 v58 模板逐字节一致；ramdisk/second/DT tail 逐字节一致；嵌入 kernel 与清零 arm64 image_size/flags 后的 Image 一致；14883344 bytes kernel slot 余量全部为零；arm64 magic 为 `0x644d5241`。
- 生成的模块及 SHA-256：
  - `evbug.ko`：`ad7fab99e0d208b816d5e7cc2023ab47db5224cbba47751bbab1e7cd86b486cf`
  - `gspca_main.ko`：`cd6bf0f09885342309e3061b20677e6217cd18fb250180aa19bcb75f157ffd25`
  - `mmc_test.ko`：`6ac8a8c6c60b50a36ae255edeab50dde4ca5a1c2269079fe42027d6b995b2`
  - `spidev.ko`：`c5241edd05db76939192da14dbbe64410d7cb4a66663b7861c5931e8139c250e`
  - `br_netfilter.ko`：`160512280fd376d1f6aaf8a0bd594426bedd32958722bc43f8ee7e91d224bad0`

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
