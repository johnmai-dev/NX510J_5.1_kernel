# Nubia Z9 Max NX510J：从 Linux 3.10.49 升级到 3.10.108，再移植到 3.11

本文记录 NX510J（MSM8994、官方 V4.01 Android 5.1 用户空间）的实际内核升级过程。重点不是给出一份看似通用的“合并上游”教程，而是解释每一阶段为什么这样做、遇到了什么症状、哪些判断后来被证明是错误的，以及如何依靠可回滚镜像和设备日志把问题缩小到具体接口。

最终结果：以努比亚公开的 3.10.49 厂商内核为硬件基线，先吸收 Linux 3.10.108 stable 修复，再合并 Linux 3.11 核心接口；保留 MSM8994 厂商驱动和 V4.01 闭源用户空间 ABI。系统可以越过开机动画进入桌面，显示、相机、音频和 Wi-Fi 均完成过真机验证。当前开发分支为 `v3.11`。

> 警告：文中的 boot 镜像、分区编号和兼容补丁仅针对 NX510J/V4.01。刷写前必须备份自己的 boot；不要把 NX512J recovery、其他 ROM 的内核或其他 MSM8994 设备的 dtb 当作可互换组件。

## 1. 基线、分支和里程碑

| 阶段 | 提交/分支 | 作用 |
| --- | --- | --- |
| 努比亚公开源码 | `5d916d7797e7` (`NX510J`) | MSM8994 板级代码和厂商驱动基线 |
| 上游 3.10.49 | `d02dae430d1f` | 给厂商树补上可追踪的 stable 历史基线 |
| NX510J 3.10.108 | `e230e01462d1`, 分支 `v3.10.108` | 完成 3.10 stable 升级并通过真机启动测试 |
| 首个可启动 3.11 端口 | `42a08997ab44` | 核心、VFS、USB 等编译和早期启动接口完成对接 |
| 3.11 可诊断版本 | `888e10c69a54` | ADB、ramoops、显示、音频等 bring-up 问题已处理 |
| 当前 3.11 | `cf13ae2c3e79`, 分支 `v3.11` | 内置可重编译的 qcacld 4.4.21.78 源码和构建脚本 |

从上游 `v3.10.49` 到 `v3.10.108` 一共有 3515 个 stable 提交。本项目没有把 3515 个补丁逐个手工复制，而是保留两个 Git 历史的亲缘关系，通过里程碑分支、分段测试和少量 NX510J 兼容提交控制风险。`v3.10.108..v3.11` 的第一父链共有 50 个项目提交（包括合并、兼容修复、诊断提交和后续驱动修复）。

## 2. 先建立能救机、能取证的环境

### 2.1 精确备份原版 boot

在改内核之前，保存了 V4.01 的原始 boot：

```text
/home/john/backups/nx510j-stock-v4.01/boot-stock-v4.01-exact.img
```

备份不是形式工作。这个设备的 `fastboot boot` 在不同 bootloader 状态下并不可靠，实际测试经常需要直接 `fastboot flash boot`，因此每轮都必须有一个已知可启动的 boot 用于回退。不要只备份 `Image.gz-dtb`；应保留完整 boot image，因为 ramdisk、命令行、页大小和 dtb 拼接方式同样会影响启动。

建议每个候选镜像同时记录：

```sh
sha256sum boot-*.img
git rev-parse HEAD
```

并把镜像名写成“设备 + ROM + 内核版本 + 诊断阶段”，避免刷错。

### 2.2 取得真正运行配置

源码里的 defconfig 不一定等于量产镜像的最终 `.config`。我们从 V4.01 原始 kernel/boot 中提取配置，并保存为：

```text
/home/john/diagnostics/nx510j-stock-v4.01-extracted.config
```

可用内核源码的 `scripts/extract-ikconfig` 尝试提取；如果镜像没有开放 `/proc/config.gz`，还可以从解包后的 kernel 二进制扫描 IKCONFIG。运行时证据也保存了 `cpuinfo`、`dmesg` 和 `kallsyms`。

一个常见误区是试图在 fastboot 中读取 `config.gz`。fastboot 环境没有运行 Linux，也没有 `/proc`，所以做不到。进入 recovery 或 system 后才可能读取 `/proc/config.gz`；是否需要 root 取决于 adbd、文件权限和 SELinux，而不是 `config.gz` 天生要求 `su`。

### 2.3 Recovery 的错误不要归因于 kernel

早期 OrangeFox/TWRP 曾出现 `/system`、`/data`、`/cache` 的 `Invalid argument`。这类问题通常来自 recovery 的旧 fstab、错误分区声明、文件系统参数或错误机型配置。它可以导致无法刷 ZIP，但不能据此断定刚编译的 system kernel 已经坏了。

NX510J 当时确认过的关键块设备包括：

```text
/system -> /dev/block/mmcblk0p30
/data   -> /dev/block/mmcblk0p38
```

因此排查顺序应是先验证分区/文件系统，再分析 ZIP updater，最后才判断 boot kernel。

## 3. 为什么没有直接采用别人适配好的 3.10.105

我们先测试过 `WouldChar/android_kernel_nubia_msm8994` 的 3.10.105 内核。现象是：可以越过努比亚 Logo，进入开机动画几秒，然后自动重启。取回的 tombstone 中有 ART/ClassLinker 等用户空间现场，但没有形成一个可以直接证明“某个 stable 提交导致崩溃”的干净证据链。

问题在于，这棵 3.10.105 树不仅改变了上游版本，还混入了针对其他系统、设备树、驱动和用户空间的适配。即使版本号更接近目标，也无法区分故障来自：

- Linux stable 变化；
- MSM8994 厂商驱动差异；
- dtb/板级配置差异；
- Android 5.1 的 ART、HAL 和闭源库 ABI；
- 构建器或 boot 打包参数。

因此最终采用的原则是：**3.10.49 能正常驱动这台 NX510J，就以它为硬件真值；把可审计的上游变化逐步带到它身上，而不是把手机迁到另一棵来历复杂的内核树。**

这也是整个项目最重要的经验。能够编译、同为 MSM8994、甚至能显示开机动画，都不足以证明一棵第三方树适合作为升级基线。

## 4. 3.10.49 到 3.10.108

### 4.1 连接厂商历史与上游 stable 历史

努比亚树和 kernel.org stable 树没有天然共同祖先。项目先用合并提交 `28737cd0c039` 把上游 `v3.10.49` 历史接到 NX510J 厂商树上。它的两个父提交分别是项目当时的 NX510J 端和上游 `d02dae430d1f`。

这样做的价值不是“让版本号好看”，而是让后续 Git 能知道哪些补丁已经存在、哪些是厂商改写、哪些需要真正合并。没有这一步，简单 cherry-pick 大批 stable 提交会产生大量重复补丁和无法解释的冲突。

### 4.2 分段推进，不把 3515 个提交当成一次升级

实际建立并测试过多个中间节点，包括 3.10.50、3.10.51、3.10.79、3.10.93、3.10.100、3.10.101、3.10.102 和 3.10.104，最后到 3.10.108。中间节点的意义是：

1. 确认问题首先发生在哪个 stable 区间；
2. 每个区间都保留能重新编译的 Git 状态；
3. 把“编译接口问题”和“真机运行回归”分开；
4. 避免每次失败都回到 3515 个候选提交。

不要只以“能看到 Logo”为通过标准。每个节点至少检查：内核版本、system 挂载、zygote/ART、ADB、触摸、显示、存储、相机、音频和网络模块。

### 4.3 3.10.108 所需的项目兼容修复

`9d53175b088` 集中处理了 stable API 与 Qualcomm 厂商代码的差异，涉及：

- arm64 内存初始化和 zero-page 屏障；
- Qualcomm PFT；
- scheduler core；
- QMI encode/decode；
- network sysctl。

`f2316f4da9f` 让老内核能在较新的主机环境构建，主要处理 dtc lexer 和 `gcc-wrapper.py`。老 Android 内核经常不是 C 代码先坏，而是依赖旧版 flex、Python 或编译器诊断格式的构建脚本先坏。把这类主机构建兼容提交独立出来，后面更容易判断“工具链失败”和“内核接口失败”。

最后还做了：

```text
e230e01462d Revert "tracing: Fix trace_printk() to print when not using bprintk()"
```

这是一个典型提醒：stable 补丁在通用上游是正确的，不代表在带有 Qualcomm/Android tracing 改写的厂商树上可以原样成立。遇到冲突时不能为了得到 `3.10.108` 字符串而机械接受上游一侧。

## 5. 从 3.10.108 合并 Linux 3.11

### 5.1 合并策略

`65a6f6c2ce5` 将 Linux v3.11（上游提交 `6e4664525b1`）合入已经连接历史的 NX510J 树。这里不是把厂商驱动替换成 3.11 的通用驱动，而是升级内核核心，同时保留对硬件和 V4.01 用户空间有效的 Qualcomm/努比亚实现。

这对 GPU 尤其重要：MSM8994 + Linux 3.11 没有一套可以直接替换手机原闭源用户空间的公开 GPU 库。正确方向是尽量维持原 3.10 厂商 KGSL/设备侧接口和原有 blobs 的契约，只对接 3.11 core API。音频、相机、WLAN 也遵循相同原则。

### 5.2 冲突必须按依赖层次解决

合并后不是“修完所有编译错误再看”，而是按下面顺序推进：

1. **Kconfig 和公共头文件**：补齐 3.11 symbol/API，删除已经移除的 SSBI 菜单；
2. **arm64/MM**：reserved-area、shmem LRU、reboot 和初始化接口；
3. **进程与调度**：Android fork hooks、scheduler、timekeeping、PM、cgroup；
4. **VFS**：dentry、inode、LSM、workqueue、`iterate`、dcache；
5. **文件系统**：ext4、JBD2、FAT、procfs、fsnotify、locks；
6. **设备核心**：GPIO、IRQ、MMC、TTY、Bluetooth、V4L2、ASoC；
7. **USB/Android gadget**：ADB 可用后才具备高效率的真机诊断通道；
8. **trace、PM、xHCI 辅助接口**。

对应的项目提交从 `38289aaeb25` 一直延伸到首个 3.11 bring-up 里程碑 `42a08997ab4`。

### 5.3 一个危险的合并坑：Git 的错误重命名匹配

大跨度合并时，Git 会按内容相似度推断 rename。厂商树里一些 Qualcomm 头文件会被错误地和上游其他文件配对；冲突看起来像“上游重命名后应删除厂商文件”，实际接受后会丢失硬件接口。`78def8e7e7b` 专门恢复了这些被错误 rename match 覆盖的 vendor headers。

处理方法：

- 不要只看冲突文件名，要看两个父提交中该文件的用途；
- 对 `include/`、`arch/arm64/` 和 Qualcomm 驱动公共头逐一核对引用者；
- 合并后用 `rg` 搜索声明和所有调用方，避免留下“一半是 3.10、一半是 3.11”的结构；
- 编译成功后仍要检查符号布局和运行 ABI。

## 6. 真机 bring-up：主要坑和真实根因

### 6.1 先让失败留下日志

仅凭“卡努比亚 Logo”无法判断卡在 bootloader、解压、早期汇编、内存初始化、initcall 还是 Android userspace。项目先加入可恢复诊断：

- `20efcfe2d43`：打开 NX510J boot 诊断配置；
- `98fc2860657`：在 ramoops 可用前增加早期 breadcrumbs；
- `283221ec810`、`fd8ac66e011`：临时追踪 `rest_init`、initcall 和异步工作；
- `60d1e3f7d57`、`38b64a10880`：定位完成后撤回高噪声临时跟踪。

调试镜像使用过如下 ramoops 区域：

```text
ramoops.mem_address=0x9ff00000
ramoops.mem_size=0x100000
ramoops.record_size=0x10000
ramoops.console_size=0x80000
ramoops.ftrace_size=0
ramoops.dump_oops=1
```

原则是：诊断代码也要形成独立提交，确认根因后能撤回；不要让临时 `printk`、强制 permissive 或 root 配置永久混进产品内核。

### 6.2 坑：误把 EGL 启动失败当成 GPU blob 不兼容

早期 3.11 可以走到 Android，但开机动画/图形服务异常。最直觉的解释是“3.11 没有匹配的 Adreno 闭源库”，于是我们做过 EGL 文件、动态链接、SELinux label、root/permissive 等多轮探针（adbdiag v2 到 v9）。这些探针有价值，但真正决定性的证据是 recovery/ADB 能看到文件，Android 的 EGL loader 却无法正常枚举 EGL 驱动目录。

根因在 VFS：老 Qualcomm/Android 文件操作仍使用 legacy `readdir`，而 3.11 core 改为 `iterate_dir`。移植后的桥接不完整，导致目录枚举失败。`e8604062c97` 补上 legacy readdir 到 `iterate_dir` 的兼容。adbdiag v10 后，系统能列出：

```text
eglSubDriverAndroid.so
libEGL_adreno.so
libGLESv1_CM_adreno.so
libGLESv2_adreno.so
libQTapGLES.so
libq3dtools_adreno.so
libq3dtools_esx.so
```

经验：动态库“存在但 loader 说找不到”时，除了路径、位数、依赖和 SELinux，还必须验证 `openat/getdents/readdir` 这一层。这里替换 GPU 驱动或 GPU blobs 不仅解决不了问题，还会引入第二套 ABI 变量。

### 6.3 坑：SMP2P IRQ domain 的半新半旧接口导致音频问题

图形恢复后，音频相关设备仍异常。3.11 的 IRQ domain 接口与 vendor `gpio-msm-smp2p` 的旧用法不一致。`c0b73ef92c0` 改为在 Linux 3.11 使用 nomap IRQ domain，使 SMP2P 中断映射与 core 预期一致。

随后发现上游 ASoC compress 的 direction 检查修复与旧版 Qualcomm 音频 HAL/驱动契约冲突，因此 `c686e0ca129` 撤回了该上游修复。这里再次说明：不能把“上游 bugfix”自动等同于“旧 Android userspace 下的兼容修复”。验证应包括 `/proc/asound/cards`、`/dev/snd`、AudioFlinger 日志和实际播放/录音。

### 6.4 坑：ramoops 自己因为禁用区大小为 0 而失效

配置里明确设置 `ramoops.ftrace_size=0`，表示不分配 ftrace 区。旧的 vendor ramoops 划分代码却对 0 调用 `rounddown_pow_of_two()`，产生下溢/错误布局，表现为 `no room for dumps`。最需要崩溃日志时，日志设施本身反而坏了。

`888e10c69a5` 的修复是只对非零 region size 做幂次向下取整。修复后启动日志确认：

```text
ramoops: attached 0x100000@0x9ff00000
```

经验：pstore 出错不一定是保留内存地址错，也要逐个检查 record/console/ftrace/pmsg 子区对 0 的处理。

### 6.5 坑：proc ptrace 权限检查使用了错误凭据

3.11 procfs 接口合并后出现权限/WARN 类问题。`47604e723e9` 改为在 proc ptrace access 检查中使用文件系统凭据（fs credentials），与 Android 进程访问 proc 节点的实际语义一致。只用临时 root 或 SELinux permissive 会掩盖这个 VFS/凭据错误，不能作为最终修复。

### 6.6 坑：原版 WLAN 模块不能跨内核直接复用

把 V4.01 的原版 `qca_cld_wlan.ko` 放到 3.11 后会出现：

```text
wlan: disagrees about version of symbol module_layout
```

即使 CPU 架构和驱动版本相同，外部模块仍与构建它的内核配置、导出符号 CRC、结构布局和 vermagic 绑定。不能通过改字符串把 3.10 模块伪装成 3.11 模块；必须用目标 3.11 源码、配置和工具链重编译。

最初编译的 qcacld 4.1.29.38 能扫描 AP，但 GScan capability 超时，说明“wlan0 出现”还不等于框架功能完整。最终选择与官方用户空间匹配的 qcacld 4.4.21.78，来源基线为 CodeLinaro 提交 `718d0aa130f54c9523e2b845c424ce250a41d8de`（CAF `LA.BF64.1.2.1.c1_rb1.19`）。

### 6.7 坑：正确版本的 qcacld 仍在 `strncmp` 崩溃

未修补的 4.4.21.78 一加载就崩溃。ramoops 调用栈落在 `strncmp`，上层是 `__hdd_netdev_notifier_call`。这看起来像坏指针或驱动源码质量问题，实际是 3.11 网络核心移植不完整造成的 notifier 参数 ABI 不一致：

- 头文件/驱动一侧认为 `data` 是 `struct netdev_notifier_info *`；
- NX510J 这棵树的 `net/core/dev.c` 仍通过 raw notifier 直接传 `struct net_device *`。

驱动把 `net_device` 首地址再次当成 notifier-info 解引用，最终把无效地址传给字符串操作。修复是在当前 NX510J 3.11 契约下直接使用：

```c
struct net_device *dev = data;
```

修复后真机日志确认：

```text
Host SW:4.4.21.78, FW:2.0.0.180, HW:QCA6174_REV3_2
Found 27 BSS, statusCode 0
Found 34 BSS, statusCode 0
```

并且 GScan 返回成功。这个问题的通用教训是：合并公共头文件后，必须核对事件的**实际发送方**。类型声明长得像 3.11，不代表 vendor 调用路径真的已经升级到 3.11。

驱动现已放入：

```text
drivers/staging/qcacld-2.0/
```

并提供：

```text
scripts/build-nx510j-qcacld.sh
```

这样后续继续升级 3.11 时，可以用同一个源码树重编模块，不再依赖服务器外部的临时驱动目录。

## 7. adbdiag v1-v17 的作用

这些编号不是 17 个“正式版本”，而是一条控制变量的诊断链：

| 阶段 | 目的/结果 |
| --- | --- |
| v1 | 建立基本 ADB 诊断入口 |
| v2 | 收集 EGL/SurfaceFlinger 失败现场 |
| v3 | 临时 permissive，区分 SELinux 与内核接口问题 |
| v4-v7 | EGL loader、文件、label、data/prelabelled 探针 |
| v8-v9 | 临时 root/SU，仅用于取得受限证据 |
| v10 | 合入 legacy `readdir` 兼容，EGL 目录枚举恢复 |
| v11 | 修正 SMP2P nomap IRQ domain |
| v12 | 验证 SMP2P/音频路径 |
| v13 | 清理高噪声临时 debug |
| v14 | 修正 proc ptrace fs credentials |
| v15 | 首轮 WLAN 测试，暴露 qcacld/netdev 崩溃 |
| v16 | 修复 ramoops 零大小子区；作为后续干净验证 boot |
| v17 | 测试 WLAN 提前加载服务；最终确认无需把它当作正式基础 |

重要的是每一版只回答一个问题。若同时改 SELinux、VFS、GPU、audio 和 WLAN，即使手机启动了，也不知道哪一项是真正修复。

## 8. 构建与复现

本次验证使用 arm64 Android GCC 4.9：

```text
ARCH=arm64
CROSS_COMPILE=/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android-
DEFCONFIG=msm8994-perf_defconfig
OUT=/home/john/build/nx510j-linux-3.11-debug
```

内核构建示例：

```sh
cd /home/john/src/NX510J_5.1_kernel-3.11-debug
make O=/home/john/build/nx510j-linux-3.11-debug \
  ARCH=arm64 \
  CROSS_COMPILE=/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android- \
  msm8994-perf_defconfig
make -j8 O=/home/john/build/nx510j-linux-3.11-debug \
  ARCH=arm64 \
  CROSS_COMPILE=/home/john/fox_6.0/prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android-
```

WLAN 模块：

```sh
scripts/build-nx510j-qcacld.sh /home/john/build/nx510j-linux-3.11-debug
```

实际可工作的干净验证 boot 为：

```text
/home/john/build/nx510j-linux-3.11-debug/boot-NX510J-V4.01-linux-3.11.0-adbdiag-v16-ramoops-zero-fix.img
SHA-256: 8dac31e13c26943a187987f0bd6b74fd74a761bbdd48fddae756eecf85b528ee
```

最终验证过的 WLAN 模块为：

```text
/home/john/build/nx510j-linux-3.11-debug/qca_cld_wlan-3.11-v4.4.21.78-netdev-fix.ko
SHA-256: 93c825dc71022b11ca32e73f6294994426127b911f6409312ab662b3504f82f0
```

二进制路径只是本次实验记录。可复现性的真正来源仍然是 Git 提交、defconfig、工具链和 boot 打包参数。

## 9. 每轮刷写后的验证清单

1. `fastboot getvar product` 再次确认设备，不因 recovery UI 文案误把 NX510J 当 NX512J；
2. 记录刷入镜像 SHA 和 Git HEAD；
3. 确认能越过 bootloader Logo，并区分“Logo 卡住”和“动画后重启”；
4. `adb wait-for-device` 后立即保存 `dmesg`、`logcat -b all`、`getprop`；
5. 检查 `/proc/version`、`/proc/cmdline` 和模块 vermagic；
6. 检查 system/data/cache 挂载，不把 recovery fstab 错误混入判断；
7. 检查 SurfaceFlinger/EGL，并实际枚举 `/system/vendor/lib*/egl`；
8. 检查触摸、存储、相机、音频播放/录音；
9. 加载 WLAN 后核对 Host/FW/HW 版本、GScan 状态、扫描结果和 pstore；
10. 重启一次再验证，排除只在热启动或残留模块状态下成功；
11. 失败后先取 `/sys/fs/pstore`，再恢复 stock boot，不要让下一轮启动覆盖唯一的崩溃记录。

## 10. 最值得保留的经验

- **从能正常工作的厂商内核向前移植**，比采用另一棵“版本更高”的整树更可控。
- **先升级 3.10 stable，再跨到 3.11**。前一阶段消化 stable 变化，后一阶段专注核心 API，变量更少。
- **编译通过只是起点**。Android 老设备最难的是 vendor driver、HAL、闭源库和 core API 之间的运行契约。
- **保留厂商硬件 ABI**。GPU、音频、相机和 WLAN 不应因为 core 升级就盲目换成其他设备的实现。
- **不要根据表象选修复方向**。EGL 报错可能是 VFS，Wi-Fi 在 `strncmp` 崩溃可能是 notifier ABI，pstore 无日志可能是零大小区域计算。
- **检查发送方和调用方，而不只检查头文件**。半移植的接口往往编译完全正常，运行时才用错误结构解释同一指针。
- **诊断能力要早于功能修复**。ADB、ramoops、早期 breadcrumbs 和可回退 boot 能把“卡 Logo”变成具体调用栈。
- **临时诊断改动必须独立且可撤回**。permissive、root/SU、initcall trace 都是探针，不是产品修复。
- **一个镜像只验证一个假设**。编号、SHA、日志目录和对应提交必须成套保存。
- **不要伪造模块兼容性**。出现 `module_layout` 不一致就用目标内核重新构建模块。

## 11. 关键提交索引

```text
28737cd0c03 Merge upstream v3.10.49 history baseline for NX510J vendor tree
65a6f6c2ce5 Merge Linux v3.11 into NX510J vendor kernel
78def8e7e7b merge: restore vendor headers from false rename matches
42a08997ab4 core: restore v3.11 trace PM and xHCI link helpers
20efcfe2d43 debug: enable recoverable NX510J boot diagnostics
e8604062c97 vfs: support legacy readdir in iterate_dir
c0b73ef92c0 gpio: smp2p: use nomap IRQ domain on Linux 3.11
c686e0ca129 Revert "ASoC: compress: Fix compress device direction check"
47604e723e9 proc: use fs credentials for ptrace access checks
888e10c69a5 pstore: handle disabled ramoops regions
cf13ae2c3e7 wifi: bundle qcacld 4.4.21.78 for NX510J 3.11
```

这份记录描述的是已经走过并有日志支撑的路径，不表示 3.11 已达到可长期日用的主线内核质量。继续向更高版本推进时，应从当前 `v3.11` 分支开新分支，先保持 V4.01 userspace 和硬件驱动不变，按 core 子系统逐段升级，并沿用本文的镜像编号、pstore 和回滚流程。
