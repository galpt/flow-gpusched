# flow-gpusched

| [English](README.md) | [Bahasa Indonesia](README_id_ID.md) | **简体中文** |
|---|---|---|

**flow-gpusched** 让 Linux 按照 CPU 调度器 [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19 的逻辑来调度显卡。它包含针对内核两个部分的补丁：

| 部分 | 脚本中的名称 | 显卡 |
|---|---|---|
| NVIDIA 开源内核驱动 | `nvidia` | NVIDIA |
| Linux 的 GPU 调度器，也称为 DRM 调度器 | `drm` | AMD，以及驱动使用该调度器的其他显卡 |

默认情况下，程序轮流使用显卡，或按请求的先后顺序使用显卡，绘制量小的程序要等待绘制量大的程序。这些补丁让内核决定哪个程序优先，以及它一次可以占用多少显卡时间。

每个程序都会按其延迟关键程度得到一个评分。绘制时间短而频繁的程序，例如桌面、视频播放器或轻量游戏，会比让显卡持续繁忙的程序更快轮到。

在 NVIDIA 显卡上，flow 还管理显存。当游戏需要的显存超过显卡所拥有的容量时，flow 会把游戏正在使用的内容留在显存中，并把未使用的内容移到计算机的内存中。它按照 Linux 的[多代 LRU](https://docs.kernel.org/admin-guide/mm/multigen_lru.html)（MGLRU）的逻辑作出决定。见[显存](#显存)。

> [!NOTE]
> 这些补丁在一台笔记本电脑的**两块显卡**上测试过，即 GeForce RTX 3050 Laptop GPU 和 AMD Radeon 680M。测试内容见[验证](#验证)。

> [!NOTE]
> 这是 `smarter-vram-management` 分支，属于**测试版本**。它包含[主分支](https://github.com/galpt/flow-gpusched/blob/main/README_zh_CN.md)的全部内容，并且还管理 NVIDIA 显卡的显存。欢迎以[测试结果](https://github.com/galpt/flow-gpusched/issues/new?template=test-result.yml)的形式提交在游戏中的结果。

> [!IMPORTANT]
> 在 NVIDIA 驱动中安装 flow 之后，请避免更新该驱动。更新会用原版驱动替换打过补丁的驱动。见[驱动更新](#驱动更新)。

## 目录

- [与默认行为的比较](#与默认行为的比较)
- [要求](#要求)
- [安装](#安装)
  - [检查是否已安装 flow](#检查是否已安装-flow)
  - [卸载](#卸载)
  - [驱动更新](#驱动更新)
  - [内核更新](#内核更新)
  - [关闭 flow](#关闭-flow)
- [设计](#设计)
  - [NVIDIA 驱动](#nvidia-驱动)
  - [显存](#显存)
  - [Linux 的 GPU 调度器](#linux-的-gpu-调度器)
  - [内核如何被打上补丁](#内核如何被打上补丁)
- [验证](#验证)
- [局限](#局限)
- [声明](#声明)
- [参见](#参见)
- [许可证](#许可证)

## 与默认行为的比较

以下两个表格显示一个轻量程序等待每幅画面的时间。该程序每幅画面占用显卡 4 毫秒，每秒绘制 60 幅，同时运行的其他程序则以最快速度绘制。如果一幅画面用时超过 16.7 毫秒，即下一幅画面本应开始的时间，就算迟到。

NVIDIA GeForce RTX 3050 Laptop GPU，620.85.02 版驱动：

| 同时运行 | 等待时间中位数，flow | 等待时间中位数，默认 | 迟到的画面，flow | 迟到的画面，默认 |
|---|---|---|---|---|
| 一个每幅画面 12 毫秒的程序 | 5.8 毫秒 | 10.5 毫秒 | 0.3% | 0% |
| 三个每幅画面分别为 12、30 和 100 毫秒的程序 | 12.7 毫秒 | 146.8 毫秒 | 23% | 97% |

AMD Radeon 680M，Linux 7.3.9：

| 同时运行 | 等待时间中位数，flow | 等待时间中位数，默认 | 迟到的画面，flow | 迟到的画面，默认 |
|---|---|---|---|---|
| 一个每幅画面 12 毫秒的程序 | 22.3 毫秒 | 39.6 毫秒 | 95% | 99% |
| 一个每幅画面 100 毫秒的程序 | 164 毫秒 | 338 毫秒 | 56% | 100% |
| 三个每幅画面分别为 12、30 和 100 毫秒的程序 | 23 毫秒 | 455 毫秒 | 90% | 100% |

这两个表格不能相互比较。AMD 芯片比表中的时间所显示的要慢，因为轻量程序即使单独运行也要等待 7.6 毫秒。而且它必须完成一幅画面才能开始另一幅，NVIDIA 显卡则不必如此。因此，大多数画面仍然迟到，但完成的速度最多快了 20 倍。

这一改善是有代价的：在轻量程序更快得到画面的同时，繁重程序的总绘制量减少了。在 AMD 芯片上，与轻量程序同时运行时，每幅画面 12 毫秒的程序每秒绘制 44 幅，而不是 50 幅。

下表显示一个行为类似游戏的程序每秒绘制的画面数，测试使用的是具有 4 GB 显存的 NVIDIA 显卡。该程序从一个地点移动到另一个地点，在每个地点使用其内存的不同部分。

| 程序的内存 | 同时使用的部分 | 上限 | flow | 默认 |
|---|---|---|---|---|
| 4.6 GB | 1.3 GB | 每秒 120 幅 | 104 | 58 |
| 5.2 GB | 2.4 GB | 每秒 60 幅 | 33 | 29 |
| 4.7 GB | 全部 | 无 | 20 | 21 |
| 3.0 GB | 全部 | 无 | 52 | 52 |

这种提升同样有代价。在到达新地点后的最初一两秒内，flow 会把那里需要的内容移回显存，部分画面耗时更长。在第一行中，使用 flow 时每分钟有 86 幅画面耗时超过 25 毫秒，不使用时为 29 幅。在第二行中，使用 flow 时每分钟有 92 幅画面耗时超过 50 毫秒，不使用时则没有。

## 要求

脚本适用于 x86-64 计算机。项目的两个部分各有自己的要求，可以只使用其中一个。

对于 NVIDIA 驱动：

- 开源驱动支持的显卡，即 GeForce GTX 16 系列、GeForce RTX 20 系列或更新的显卡
- **620.85.02** 版驱动，来自以下软件包之一：

| 发行版 | 驱动软件包 |
|---|---|
| CachyOS、Arch Linux 及其衍生发行版 | `nvidia-open-dkms` |
| Fedora 44 | [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) 的 `akmod-nvidia` |
| Ubuntu 24.04 和 26.04 | `nvidia-dkms-620-open` |

CachyOS 还为其内核提供已经编译好的驱动，例如软件包 `linux-cachyos-nvidia-open`。Arch Linux 的 `nvidia-open` 软件包也属于这一类。flow 无法添加到这些驱动中。因此，脚本会用 `nvidia-open-dkms` 替换它们，由该软件包在计算机上编译同一版本的驱动，并安装内核的头文件。脚本在替换之前会先询问，如果出现失败，会恢复预编译的驱动。不支持 Debian 13，因为其驱动版本较旧。

显存管理随 NVIDIA 部分一起提供，其要求比该部分的其余内容更多：

- GeForce RTX 30 系列或更新的显卡，因为较旧的显卡不会告知 flow 它们使用了哪些内存。在这些显卡上，flow 只负责调度。
- 使用 Vulkan 并允许驱动移动其内存的 64 位游戏。这包括通过 DXVK 或 VKD3D-Proton 运行的 Windows 游戏，例如在 Proton 中运行的游戏。
- C 编译器和 `make`，驱动软件包同样需要它们

对于 Linux 的 GPU 调度器：

- 驱动使用该调度器的显卡，例如使用 `amdgpu` 的 AMD 显卡
- **Linux 7.3** 或 **7.4**，以及该内核的头文件
- DKMS、`patch` 和 `make`，对应的软件包为 `dkms`、`patch` 和 `make`

Arch Linux、CachyOS 和 Fedora 44 提供这样的内核。Ubuntu 24.04、Ubuntu 26.04 和 Debian 13 的内核较旧。如果启用了 Secure Boot，则必须已注册 DKMS 用来签名模块的密钥。

不支持使用只读镜像的系统，例如 Fedora Silverblue 和 Bazzite。

## 安装

```sh
git clone -b smarter-vram-management https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

脚本会说明将要做什么，并在更改任何内容之前询问。它会为每个受支持且装有头文件的内核，把 flow 加入计算机所使用的各个部分。如果失败，脚本会恢复原版。flow 在计算机下次重启后开始运行。

如果只选择一个部分，可以加上其名称，例如 `sudo ./flow-gpusched.sh install drm`。`status` 和 `uninstall` 也是如此。

对于 Fedora 和 Ubuntu 上的 NVIDIA 驱动，脚本还会从 NVIDIA 下载约 25 MB 的驱动源代码，并与已知的校验和进行比较。

在一台配备 Ryzen 7 6800H、只有一个内核的笔记本电脑上，安装 GPU 调度器用了大约 20 秒，编译 NVIDIA 驱动用了大约一分钟。处理器越慢、内核越多，所需时间越长。卸载 NVIDIA 部分所需的时间应与安装大致相同，因为需要重新编译原来的驱动。

### 检查是否已安装 flow

```sh
./flow-gpusched.sh status
```

该命令无需 root 权限，也不会更改任何内容。在正在运行 flow 的计算机上，输出如下：

```
== NVIDIA driver ==
Running driver:    620.85.02, with flow 5.3.19-r3, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r3
Video memory:      managed by the layer of flow 5.3.19-r3
Flow is installed and running.

== GPU scheduler of Linux ==
Running scheduler:   with flow 5.3.19-r2, turned on, used by amdgpu
Installed scheduler:
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r2
Flow is installed and running.
```

结果来自驱动和调度器本身，而不是安装时留下的记录。*Running* 表示当前正在使用的版本，它在 `/proc/driver/nvidia/flow` 和 `/sys/module/gpu_sched/version` 中给出其 flow 版本。*Installed* 表示下次重启后将使用的版本，其下方各行显示每个内核的文件是否包含 flow。在安装之后、重启之前，两者并不相同。

`5.3.19` 是 scx_flow 的版本，其后的数字是各部分各自的发布次数，因此两个部分的数字可能不同。

为便于在其他脚本中使用，如果已安装 flow，退出状态为 0；未安装则为 3；仅部分安装或安装了其他版本则为 4。计算机上不受支持的部分不计算在内。

`install` 和 `uninstall` 会先进行同样的检查。如果 flow 已经安装，或本来就不存在，它们不会更改任何内容。

### 卸载

```sh
sudo ./flow-gpusched.sh uninstall
```

脚本会重新编译原版 NVIDIA 驱动，放回原版 GPU 调度器，并删除它添加的所有内容。原版在计算机下次重启后开始运行。

如果脚本替换过预编译的 NVIDIA 驱动，则会将其恢复。DKMS 和内核的头文件会保留，因为其他驱动可能需要它们。如果某个内核的驱动不是由脚本替换的，例如后来安装的内核，则 `nvidia-open-dkms` 也会保留，但不带 flow。

### 驱动更新

**NVIDIA 驱动中装有 flow 期间，请避免更新该驱动。**该补丁针对一个特定的驱动版本。当发行版安装更新的版本时，打过补丁的驱动会被原版驱动替换，显卡将在没有 flow 的情况下使用。计算机仍能正常工作，`./flow-gpusched.sh status` 会显示 flow 已不存在。

如需在更新的驱动版本上使用 flow，请[提交 issue](https://github.com/galpt/flow-gpusched/issues/new/choose)，请求支持该版本。对于[要求](#要求)的表格中没有的 Linux 发行版，也是如此。

可以让驱动软件包不被更新。驱动的所有软件包必须保持同一版本。

| 发行版 | 如何保留驱动版本 |
|---|---|
| CachyOS、Arch Linux | 把 `nvidia-open-dkms`、`nvidia-utils` 等驱动软件包加入 `/etc/pacman.conf` 的 `IgnorePkg` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold`，后接已安装的 `nvidia` 和 `libnvidia` 软件包名称 |

> [!TIP]
> 在 CachyOS 和 Arch Linux 上，只需在 `/etc/pacman.conf` 的 `[options]` 部分写一行。此后 `sudo pacman -Syu` 会跳过这些软件包，并更新其他所有软件包，包括内核。如果安装了 `lib32-nvidia-utils` 或 `nvidia-settings`，也必须把它们加入这一行。
>
> ```
> IgnorePkg = nvidia-open-dkms nvidia-utils
> ```

驱动更新也可能修复安全问题，而且旧驱动可能无法为新得多的内核编译。因此，保留旧驱动的时间不应超过新版本得到支持所需的时间。

### 内核更新

对于 NVIDIA 驱动，新内核不是问题。只要安装了该内核的头文件，发行版就会为其编译带有 flow 的驱动。

对于 GPU 调度器，Linux 7.3 或 7.4 的更新版本也是如此。更新系列的内核，例如 7.5，会使用其自带的调度器，`./flow-gpusched.sh status` 会显示该内核不受支持。如需在其上使用 flow，请[提交 issue](https://github.com/galpt/flow-gpusched/issues/new/choose)。

### 关闭 flow

无需卸载即可关闭 flow。

对于 Linux 的 GPU 调度器，内核选项 `gpu_sched.sched_policy=1` 会选择默认调度器。也可以在启动菜单中输入该选项，仅对一次启动生效，这在屏幕一直黑屏时很有用。

对于 NVIDIA 驱动，以下文件从下次重启起关闭 flow：

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

如果计算机的 initramfs 包含 NVIDIA 驱动，之后必须重新生成 initramfs。删除该文件即可重新开启 flow。如果发行版自己设置了 `NVreg_RegistryDwords`，则需要把该设置加到其设置中，并以分号分隔。

使用环境变量 `DISABLE_FLOW_VRAM=1` 可以为单个程序关闭显存管理。在 Steam 中，游戏的启动选项应写为：

```sh
DISABLE_FLOW_VRAM=1 %command%
```

## 设计

### NVIDIA 驱动

显卡在通道组之间切换，程序通过通道提交工作。通道组之于显卡，就如同任务之于 CPU。flow 从显卡的日志中读取每个组何时开始、何时停止，并由此推算该组多久唤醒一次、每次运行多久，从而得出其延迟关键程度评分。

下一个运行的组仍由显卡的固件自行选择。大约每 10 毫秒，flow 会重新决定各组如何轮流，并把变化告知固件：

- 延迟关键且只需短暂使用显卡的组参与每一轮，并可以完成其工作。
- 只要存在这样的组，让显卡持续繁忙的各组就彼此轮流。它们每次运行的时间可短至 0.5 毫秒，显卡可以在一幅画面绘制到一半时中断它们。
- 如果没有延迟关键的组，各组平均分享显卡。

如果程序自行为其组选择了设置，flow 不会更改该组。

如果计算机在某个程序的画面绘制到一半被中断时挂起，显卡会终止该程序。使用原版驱动时，如果程序自行请求这种中断，也会发生同样的情况。因此，在挂起之前，flow 会等待显卡完成已提交的画面，最多等待一秒。

### 显存

显存用满时，原版驱动会把游戏新分配的内存放到计算机的内存中，并一直留在那里。显卡要通过慢得多的 PCI Express 总线读取它，即使显存中占满了游戏并不使用的内容。

在这里，flow 由两部分组成：

- **驱动**让显卡统计它使用了哪些内存，并在 `/proc/driver/nvidia/gpus/*/flow_memory` 中向每个程序提供结果。程序在其中只能看到自己的内存。驱动移动内存所需的时间也更短，并让移回的内存保持与之前相同的页面类型（page kind）。如果不这样做，读取速度最多会慢六倍。
- **层**是 Vulkan 加载到每个程序中的一个库，与 MangoHud 的方式相同。它大约每 0.6 秒读取一次驱动的列表，决定哪些内容应当位于显存中，并通过 `VK_EXT_pageable_device_local_memory` 的优先级向驱动提出请求。在不使用该扩展的程序中、在其他显卡上以及使用其他驱动时，它不执行任何操作。

决策逻辑与 Linux 7.3 中的 MGLRU 相同。内存按最后一次使用的时间分为最多四代，最旧的一代最先移出。层级、PID 控制器以及到再次使用为止的距离，会保护那些很快又要移回的内容。最近一秒内使用过的内存绝不会移出。

显存与 MGLRU 所针对的内存不同，因此 flow 在以下方面与其不同：

| | MGLRU | flow |
|---|---|---|
| 单位 | 4 KB 页面或更大的 folio | 游戏的整块分配，按 64 KB 页面计数 |
| 使用情况的来源 | 页表 | 显卡的访问计数器，以 2 MB 为单位 |
| 视为已使用的内存 | 任何访问都算 | 最近一秒内使用了分配的四分之一以上 |
| 类型 | 匿名页和文件页 | 显卡写入的内容（例如渲染目标）和加载的内容（例如纹理） |
| 已使用内存的相邻部分 | 一并查看 | 不查看 |
| 分组 | 每个内存 cgroup 一组 | 每个游戏一组 |
| 老化 | 内存不足时，或按请求进行 | 每 1.2 秒一次 |
| 所有内存都在使用时 | 终止一个程序 | 不移动任何内容 |
| 移出 | 由内核自己完成 | 由驱动完成，flow 只能提出请求 |

MGLRU 中完全没有的内容，源于上表的最后一点以及移动所需的时间：

- 每次移动一块分配，之后有一段停顿，同时处于移动中的内容最多为 256 MB。较小的分配优先。
- 移回的分配至少停留 3 秒，每次再度移回时停留更久。
- 驱动没有移走的分配会在 30 秒内保持不动，每次再度发生时时间更长。
- 保留游戏选择的优先级。优先级较高的内存绝不会为优先级较低的内存让位。
- 显存中有 96 MB 保持空闲，供驱动自身使用。
- CPU 可以写入的内存，或由多个程序共用的内存，不会被移动。

### Linux 的 GPU 调度器

`amdgpu` 等驱动把作业交给它们共用的调度器，即模块 `gpu-sched`。默认情况下，它按到达顺序把作业发送给显卡，并始终让另一个作业在显卡上等待。显卡不会为了另一个作业而中断当前作业，因此轻量程序要等待在其作业之前发送的所有作业。

发送作业的程序之于该调度器，就如同任务之于 CPU。flow 改变了两点：

- 延迟关键的程序的作业优先。其他作业按其虚拟截止时间依次进行，等待过久的程序会在其间轮到。
- 只要有延迟关键的程序处于活动状态，其他程序就不得提前发送作业，除非显卡剩余的工作不足 0.5 毫秒。只要存在不长时间计算的程序，长时间计算的程序也同样受此限制。

如果显卡没有作业，就总会发送一个作业，因此只要还有工作，显卡就不会空闲。内核自身的作业保持原有顺序。flow 是该调度器的一个新策略，与已有的策略并存。

挂起之前，`amdgpu` 会等待已经在显卡上的作业，但不会等待仍在调度器中排队的作业。这些作业可能在显卡正在关闭时到达显卡。因此，flow 会让调度器先完成所有排队的作业，时间是在程序停止之后、任何设备挂起之前。选择其他策略时也是如此。如果 10 秒后显卡仍有工作，挂起会被取消，计算机保持开机状态。

`xe` 和 `nouveau` 驱动为每个程序使用单独的调度器，因此 flow 在那里作用不大。`i915` 驱动不使用该调度器。

### 内核如何被打上补丁

`patches/nvidia` 中为每个受支持的驱动版本提供一个补丁。在这些补丁中，flow 位于自己的文件中：`flow_calc.h` 包含公式，`flow_policy.c` 负责决策，`kernel_graphics_flow.c` 负责与驱动的连接。对于显存，`flow_counter.c` 读取访问计数器，`flow_memory.c` 维护列表，`nv-flow-pages.c` 为移动预备内存。

`vram` 中是层。MGLRU 位于 `flow_lru.c`，其中的函数与原版同名，`flow_vram.c` 决定移动哪些内容，`layer.c` 负责与 Vulkan 的连接。脚本会编译它，并将其放入 `/usr/local/lib/flow-gpusched`。文件 `/etc/vulkan/implicit_layer.d/flow_vram.json` 把它告知 Vulkan。

`patches/nvidia/fixes` 中是针对驱动自身错误的修复，NVIDIA 尚未发布这些修复。这些错误多发生在游戏中以及显存快要用满时，使用多种显卡的用户已[向 NVIDIA 报告](https://github.com/NVIDIA/open-gpu-kernel-modules/issues/1540)。对于 620.85.02，共有四个修复：

| 修复 | 错误 | 作者 |
| --- | --- | --- |
| `1-failed-mappings.patch` | 内存映射失败后，整个桌面卡死或内核崩溃 | [Bruno Magalhães](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542) |
| `2-partial-unmaps.patch` | 程序取消部分内存的映射后，内核日志中出现 `Failed to insert new mapping node` | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1705) |
| `3-shifted-unmaps.patch` | 取消映射的请求所带地址略微偏高，之后出现 `can't update VA space for mapping` | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1706) |
| `4-replaced-mappings.patch` | 以不同的标志再次映射同一块内存时，出现 `can't update VA space for mapping` | flow-gpusched，依据 [Fardouk-14 的跟踪记录](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542#issuecomment-8255828975) |

如果发行版的源代码已经包含某个修复（例如 CachyOS 已包含第一个），脚本就不会再添加它。

`patches/linux` 中为每个受支持的 Linux 系列提供一个补丁，`sources` 中是补丁所针对的调度器文件，与随 Linux 7.3.11 和 7.4 发布的文件相同。其中 `sched_flow_calc.h` 包含公式，`sched_flow.c` 负责决策，`sched_suspend.c` 负责挂起之前的工作。驱动与调度器共用的数据结构保持不变，因此只需编译调度器，而不必编译整个内核。如果某个内核的这些结构不同，编译会停止。

脚本不会更改 NVIDIA 驱动软件包中的源代码。它添加的内容取决于发行版如何编译驱动：

- 使用 DKMS 时，文件 `/etc/dkms/nvidia-620.85.02.conf` 会在每次编译该版本时应用补丁。
- 使用 akmods 时，链接 `/usr/src/akmods/nvidia-kmod.latest` 指向驱动软件包的一个修改过的副本。

Linux 的 GPU 调度器是一个单独的 DKMS 软件包 `flow-gpu-sched`。DKMS 会保留原版模块，并在移除该软件包时将其放回。

NVIDIA 驱动的其他文件位于 `/usr/src/flow-gpusched`。有些发行版提供的该驱动核心不附带源代码。这时，脚本会用 NVIDIA 为同一版本发布的源代码编译核心。

## 验证

以下内容在一台配备 GeForce RTX 3050 Laptop GPU、负责绘制桌面的 AMD Radeon 680M、CachyOS 和 Linux 7.3.9 的笔记本电脑上检查过。

- NVIDIA 显卡休眠过之后，以及在 AMD 芯片上第二次测量时，[与默认行为的比较](#与默认行为的比较)中的数值保持不变。
- 在有两个和三个繁重程序同时运行时，挂起期间正在 NVIDIA 显卡上绘图的程序在唤醒后继续运行。
- 脚本安装了 flow，重启后驱动和调度器带着 flow 运行。
- 在这些测试中，内核日志没有出现来自 flow 或显卡的错误。
- NVIDIA 驱动的决策部分在一台没有显卡的计算机上通过了 720 万个随机步骤，其间会随机出现内存耗尽和固件调用失败。

Linux 的 GPU 调度器还在带有模拟显卡的虚拟机中测试过。内核自带的调度器测试在 Linux 7.3.9 和 7.4 上通过，随机启动、退出和被终止的程序没有丢失任何作业。内核的内存和锁检查没有报告与 flow 有关的问题。内核自带的一项测试在这两个版本上都存在内存错误，无论是否带有 flow。为 CachyOS 的 Linux 7.4-rc7 软件包编译的模块也在其中运行过。

脚本在 Arch Linux、CachyOS、Fedora 44、Ubuntu 24.04 和 Ubuntu 26.04 的容器中测试过。在这些容器中，在发行版受支持的范围内，两个部分都编译并安装了 flow，随后又卸载，之后所有文件都与原来相同。还尝试了编译失败、安装中断、驱动更新和新内核的情况，但并非在每个发行版上都试过。在 Arch Linux 和 CachyOS 上，还测试了替换并恢复预编译的 NVIDIA 驱动，在 CachyOS 上还包括出现失败和中断之后的情况。在容器中编译的内容没有在显卡上运行过。

针对卡死的修复用其作者的测试检查过，该测试无需显卡即可运行驱动的代码。使用 620.85.02 的原始源代码时，测试永远不会结束；加入修复后，测试通过。其他修复在 GeForce RTX 3050 Laptop GPU 上检查过，所用程序会向驱动发送引发这些错误的请求。驱动执行了这些请求，并且仍然拒绝了本应失败的请求。随后一款游戏运行了 15 分钟，其中超过四分钟显存几乎用满，内核日志中没有出现任何上述错误。

Linux 的 GPU 调度器带有 flow 5.3.19-r2 时，在每幅画面分别为 4、12 和 100 毫秒的程序使 AMD 芯片满负荷运行的情况下，笔记本电脑四次测试均正常挂起并唤醒。这些程序随后继续运行，等待时间保持不变。使用上一个版本 5.3.19-r1 时，笔记本电脑在同样的测试中未能唤醒，无论是使用 flow，还是使用打过补丁的调度器的默认策略 `gpu_sched.sched_policy=1`。尚未以这种方式测试未打补丁的调度器。在虚拟机中，没有这项更改时，有作业在模拟显卡关闭后到达显卡，有这项更改时则没有。

显存管理在 GeForce RTX 3050 Laptop GPU 上检查过，使用了比较部分最后一个表格中的程序，以及游戏 inZOI。测试时另一个程序占用了一部分显存，使游戏无法完全放入。在四分钟内，使用发布前不久的测试版本时，游戏使用 flow 时每秒绘制 44.0 幅画面，不使用时为 42.9 幅；耗时超过 60 毫秒的画面，使用 flow 时有 7 幅，不使用时有 1 幅。inZOI 始终在使用其大部分内存，因此 flow 可移动的内容很少。层也在 Steam Linux Runtime 3 和 4 的容器中成功加载，Proton 在这些容器中运行游戏。层还在没有显卡的计算机上通过了游戏模拟，其间移动会随机失败。

休眠到磁盘、装有多块 NVIDIA 显卡的计算机、使用 CUDA 进行计算的程序，以及 `amdgpu` 以外的驱动尚未测试。

## 局限

- 这些补丁只在两块显卡上使用过。
- 只有当游戏拥有其未使用的内存时，显存管理才有帮助。如果游戏同时使用的内容超过显存所能容纳的量，flow 则没有帮助，游戏可能比没有 flow 时略慢。
- 在游戏中更换地点之后，部分画面耗时更长，如[比较](#与默认行为的比较)部分所示。
- 不管理 32 位游戏、使用 OpenGL 的游戏以及通过 Flatpak 安装的程序的显存。
- `patches/nvidia/fixes` 中的修复涵盖了上述错误的已知原因。仍可能存在其他原因。附上内核日志的 issue 有助于找到它们。
- 在 AMD 显卡繁忙时挂起计算机，仅在一台笔记本电脑上测试过。在没有 flow 或使用 5.3.19-r1 的情况下，挂起之前关闭游戏和其他绘制量大的程序更为安全。
- 对于显卡不会中断的绘制步骤，flow 无法将其缩短。对于 Linux 的 GPU 调度器，这样的步骤是一整个作业。因此，在有繁重的程序同时运行时，轻量程序的画面仍可能迟到。
- 在 NVIDIA 显卡上，如果计算机挂起时某个程序还有超过一秒的工作在等待，该程序之后可能会被终止。
- 在 NVIDIA 显卡上，如果程序自行允许中断，但没有选择如何轮流，该设置可能会被应用两次。在对同时选择了两者的程序进行的测试中，较早的版本曾使这类程序在关闭时卡住。

## 声明

flow-gpusched 的目标是在硬件有限时，通过更好的软件获得更高的性能。内存、存储设备和显卡价格昂贵，并非每个人都能为了流畅地玩游戏而购买更好的计算机。

本节主要面向游戏和反作弊软件的开发者。用于显存的层会加载到游戏中，方式与 MangoHud 和其他 Vulkan 层相同。它查看游戏分配了多少显卡内存以及显卡使用了其中哪些部分，并请求驱动把这些部分保留在显存中。

- 它不读取也不更改游戏内存的内容、游戏的文件或网络流量。
- 它不改变游戏绘制的内容，也不向玩家提供任何信息或相对于他人的优势。
- 它不隐藏自己。它的名称是 `VK_LAYER_FLOW_vram`，其全部源代码都在本仓库中。

游戏是否接受 Vulkan 层由其开发者决定。不确定的玩家可以为某个游戏[关闭该层](#关闭-flow)。欢迎有疑问或顾虑的开发者[提交 issue](https://github.com/galpt/flow-gpusched/issues/new/choose)。

## 参见

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19)，flow 所源自的 CPU 调度器
- [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag)，将 flow 用作一台路由器的 CPU 调度器
- [ultra-kernel-reno5f](https://github.com/galpt/ultra-kernel-reno5f)，将 flow 用于一部手机的 CPU 和图形芯片
- Linux 文档中的[多代 LRU](https://docs.kernel.org/admin-guide/mm/multigen_lru.html)
- [NVIDIA Linux 开源 GPU 内核模块源代码](https://github.com/NVIDIA/open-gpu-kernel-modules)
- Linux 文档中的 [DRM GPU 调度器](https://docs.kernel.org/gpu/drm-mm.html#gpu-scheduler)

## 许可证

本项目依据两个许可证分发，各自适用于自己的部分：

- flow 的代码以及本仓库中的其他所有内容适用 GNU 通用公共许可证第 2 版（仅此版本）（[LICENSE-GPL](LICENSE-GPL)）。
- 补丁中来自 NVIDIA 驱动的代码行，以及 Linux 的 GPU 调度器的文件和代码行，适用 MIT 许可证（[LICENSE-MIT](LICENSE-MIT)）。`vram/include` 中的 Vulkan 头文件也是如此。

补丁的 [SPDX](https://spdx.dev) 许可证标识符为 `GPL-2.0-only AND MIT`。带有 flow 的驱动或调度器包含这两部分，必须依据 GPL 再分发。详情见 [COPYRIGHT.md](COPYRIGHT.md)。

GPL 是 [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 的许可证，flow 的代码源自 scx_flow。用于显存的代码源自 Linux 的多代 LRU，它适用同一许可证。延迟关键程度评分的形式与 [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd) 中的相同。

贡献的内容按照其所更改部分的许可证接受。参与贡献的方式见 [CONTRIBUTING.md](CONTRIBUTING.md)。

本项目与 NVIDIA 和 AMD 没有关联。
