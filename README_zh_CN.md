# flow-gpusched

| [English](README.md) | [Bahasa Indonesia](README_id_ID.md) | **简体中文** |
|---|---|---|

**flow-gpusched** 是 NVIDIA 开源内核驱动的一个补丁。默认情况下，显卡的固件让所有在其上绘图的程序平等地轮流运行，绘制量小的程序要等待绘制量大的程序。该补丁让驱动按照 CPU 调度器 [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19 的逻辑，决定每个程序可以运行多久、多频繁。

每个程序都会按其延迟关键程度得到一个评分。绘制时间短而频繁的程序，例如桌面、视频播放器或轻量游戏，能更快轮到，而让显卡持续繁忙的程序会为其让路而被中断。

本项目是 [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag) 和 [flow-cpusched-reno5f](https://github.com/galpt/flow-cpusched-reno5f) 的姊妹项目，这两个项目把同样的逻辑带到了一台路由器和一部手机的 CPU 调度器中。面向 AMD 显卡的补丁正在计划中。

> [!NOTE]
> 该补丁在**一块显卡**上测试过，即 GeForce RTX 3050 Laptop GPU。测试内容见[验证](#验证)。

> [!IMPORTANT]
> 安装 flow 之后，请避免更新 NVIDIA 驱动。更新会用原版驱动替换打过补丁的驱动。见[驱动更新](#驱动更新)。

## 目录

- [与默认行为的比较](#与默认行为的比较)
- [要求](#要求)
- [安装](#安装)
  - [检查是否已安装 flow](#检查是否已安装-flow)
  - [卸载](#卸载)
  - [驱动更新](#驱动更新)
  - [关闭 flow](#关闭-flow)
- [设计](#设计)
  - [挂起](#挂起)
  - [驱动如何被打上补丁](#驱动如何被打上补丁)
- [验证](#验证)
- [局限](#局限)
- [参见](#参见)
- [许可证](#许可证)

## 与默认行为的比较

下表显示一个轻量程序等待每幅画面的时间。该程序每幅画面占用显卡 4 毫秒，每秒绘制 60 幅，同时运行的其他程序则以最快速度绘制。测量使用 GeForce RTX 3050 Laptop GPU 和 620.85.02 版驱动。

| 同时运行 | 等待时间中位数，flow | 等待时间中位数，默认 | 迟到的画面，flow | 迟到的画面，默认 |
|---|---|---|---|---|
| 一个每幅画面 12 毫秒的程序 | 5.8 毫秒 | 10.5 毫秒 | 0.3% | 0% |
| 三个每幅画面分别为 12、30 和 100 毫秒的程序 | 12.7 毫秒 | 146.8 毫秒 | 23% | 97% |

如果一幅画面用时超过 16.7 毫秒，即下一幅画面本应开始的时间，就算迟到。这一改善是有代价的：在轻量程序及时得到画面的同时，三个繁重程序的总绘制量减少了。

## 要求

- NVIDIA 开源内核驱动支持的显卡，即 GeForce GTX 16 系列、GeForce RTX 20 系列或更新的显卡
- x86-64 计算机
- **620.85.02** 版驱动，来自以下软件包之一：

| 发行版 | 驱动软件包 |
|---|---|
| CachyOS、Arch Linux 及其衍生发行版 | `nvidia-open-dkms` |
| Fedora 44 | [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) 的 `akmod-nvidia` |
| Ubuntu 24.04 和 26.04 | `nvidia-dkms-620-open` |

CachyOS 还为其内核提供已经编译好的驱动，例如软件包 `linux-cachyos-nvidia-open`。flow 无法加入这些软件包，因此需要改为安装 `nvidia-open-dkms`。不支持 Debian 13，因为其驱动版本较旧。也不支持使用只读镜像的系统，例如 Fedora Silverblue 和 Bazzite。

## 安装

```sh
git clone https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

脚本会说明将要做什么，并在更改任何内容之前询问。它会为每个装有该驱动及内核头文件的内核重新编译带有 flow 的驱动。如果失败，脚本会恢复原版驱动。flow 在计算机下次重启后开始运行。

在 Fedora 和 Ubuntu 上，脚本还会从 NVIDIA 下载约 25 MB 的驱动源代码，并与已知的校验和进行比较。

### 检查是否已安装 flow

```sh
./flow-gpusched.sh status
```

该命令无需 root 权限，也不会更改任何内容。在正在运行 flow 的计算机上，输出如下：

```
Running driver:    620.85.02, with flow 5.3.19-r1, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r1

Flow is installed and running.
```

结果来自驱动本身，而不是安装时留下的记录。*Running driver* 是当前正在使用的驱动，它在 `/proc/driver/nvidia/flow` 中给出其 flow 版本。*Installed driver* 是下次重启后将使用的驱动，其下方各行显示每个内核的驱动文件是否包含 flow。在安装之后、重启之前，两者并不相同。

为便于在其他脚本中使用，如果已安装 flow，退出状态为 0；未安装则为 3；仅部分安装或为其他驱动版本安装则为 4。

`install` 和 `uninstall` 会先进行同样的检查。如果 flow 已经安装，或本来就不存在，它们不会更改任何内容。

### 卸载

```sh
sudo ./flow-gpusched.sh uninstall
```

脚本会重新编译原版驱动，并删除它添加的所有内容。原版驱动在计算机下次重启后开始运行。

### 驱动更新

**安装 flow 期间，请避免更新 NVIDIA 驱动。**该补丁针对一个特定的驱动版本。当发行版安装更新的版本时，打过补丁的驱动会被原版驱动替换，显卡将在没有 flow 的情况下使用。计算机仍能正常工作，`./flow-gpusched.sh status` 会显示 flow 已不存在。

如需在更新的驱动版本上使用 flow，请[提交 issue](https://github.com/galpt/flow-gpusched/issues/new/choose)，请求支持该版本。对于[要求](#要求)的表格中没有的 Linux 发行版，也是如此。

新内核不是问题。只要安装了该内核的头文件，发行版就会为其编译带有 flow 的驱动。

可以让驱动软件包不被更新。驱动的所有软件包必须保持同一版本。

| 发行版 | 如何保留驱动版本 |
|---|---|
| CachyOS、Arch Linux | 把 `nvidia-open-dkms`、`nvidia-utils` 等驱动软件包加入 `/etc/pacman.conf` 的 `IgnorePkg` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold`，后接已安装的 `nvidia` 和 `libnvidia` 软件包名称 |

驱动更新也可能修复安全问题，而且旧驱动可能无法为新得多的内核编译。因此，保留旧驱动的时间不应超过新版本得到支持所需的时间。

### 关闭 flow

无需卸载即可关闭 flow。以下文件从下次重启起将其关闭：

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

如果计算机的 initramfs 包含 NVIDIA 驱动，之后必须重新生成 initramfs。删除该文件即可重新开启 flow。如果发行版自己设置了 `NVreg_RegistryDwords`，则需要把该设置加到其设置中，并以分号分隔。

## 设计

显卡在通道组之间切换，程序通过通道提交工作。通道组之于显卡，就如同任务之于 CPU。flow 从显卡的日志中读取每个组何时开始、何时停止，并由此推算该组多久唤醒一次、每次运行多久，从而得出其延迟关键程度评分。

下一个运行的组仍由显卡的固件自行选择。大约每 10 毫秒，flow 会重新决定各组如何轮流，并把变化告知固件：

- 延迟关键且只需短暂使用显卡的组参与每一轮，并可以完成其工作。
- 只要存在这样的组，让显卡持续繁忙的各组就彼此轮流。它们每次运行的时间可短至 0.5 毫秒，显卡可以在一幅画面绘制到一半时中断它们。
- 如果没有延迟关键的组，各组平均分享显卡。

如果程序自行为其组选择了设置，flow 不会更改该组。

### 挂起

如果计算机在某个程序的画面绘制到一半被中断时挂起，显卡会终止该程序。使用原版驱动时，如果程序自行请求这种中断，也会发生同样的情况。因此，在挂起之前，flow 会等待显卡完成已提交的画面，最多等待一秒。

### 驱动如何被打上补丁

`patches/nvidia` 中为每个受支持的驱动版本提供一个补丁。flow 位于自己的文件中：`flow_calc.h` 包含公式，`flow_policy.c` 负责决策，`kernel_graphics_flow.c` 负责与驱动的连接。

脚本不会更改驱动软件包中的源代码。它添加的内容取决于发行版如何编译驱动：

- 使用 DKMS 时，文件 `/etc/dkms/nvidia-620.85.02.conf` 会在每次编译该版本时应用补丁。
- 使用 akmods 时，链接 `/usr/src/akmods/nvidia-kmod.latest` 指向驱动软件包的一个修改过的副本。

其他文件位于 `/usr/src/flow-gpusched`。有些发行版提供的驱动核心不附带源代码。这时，脚本会用 NVIDIA 为同一版本发布的源代码编译核心。

## 验证

以下内容在一台配备 GeForce RTX 3050 Laptop GPU、CachyOS 和 Linux 7.3.9 的笔记本电脑上检查过。

- 显卡休眠过之后，[与默认行为的比较](#与默认行为的比较)中的数值保持不变。
- 在有两个和三个繁重程序同时运行时，挂起期间正在绘图的程序在唤醒后继续运行。
- 脚本安装了 flow，重启后驱动带着 flow 运行。
- 在这些测试中，内核日志没有出现来自 flow 或显卡的错误。
- 决策部分在一台没有显卡的计算机上通过了 720 万个随机步骤，其间会随机出现内存耗尽和固件调用失败。

脚本在 Arch Linux、Fedora 44、Ubuntu 24.04 和 Ubuntu 26.04 的容器中测试过。在这些容器中，分别编译并安装了带有和不带 flow 的驱动，之后驱动软件包的所有文件都与原来相同。还尝试了编译失败、安装中断、驱动更新和新内核的情况，但并非在每个发行版上都试过。在容器中编译的驱动没有在显卡上运行过。

休眠到磁盘、装有多块 NVIDIA 显卡的计算机，以及使用 CUDA 进行计算的程序尚未测试。

## 局限

- 该补丁只在一块显卡上使用过。
- 对于显卡不会中断的单个绘制步骤，flow 无法将其缩短。因此，在有非常繁重的程序同时运行时，轻量程序的部分画面仍会迟到。
- 如果计算机挂起时某个程序还有超过一秒的工作在等待，该程序之后可能会被终止。
- 如果程序自行允许中断，但没有选择如何轮流，该设置可能会被应用两次。在对同时选择了两者的程序进行的测试中，较早的版本曾使这类程序在关闭时卡住。

## 参见

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19)，flow 所源自的 CPU 调度器
- [NVIDIA Linux 开源 GPU 内核模块源代码](https://github.com/NVIDIA/open-gpu-kernel-modules)

## 许可证

本项目依据两个许可证分发，各自适用于自己的部分：

- flow 的代码以及本仓库中的其他所有内容适用 GNU 通用公共许可证第 2 版（仅此版本）（[LICENSE-GPL](LICENSE-GPL)）。
- 补丁中来自 NVIDIA 驱动的代码行适用 MIT 许可证（[LICENSE-MIT](LICENSE-MIT)）。

补丁的 [SPDX](https://spdx.dev) 许可证标识符为 `GPL-2.0-only AND MIT`。带有 flow 的驱动包含这两部分，必须依据 GPL 再分发。详情见 [COPYRIGHT.md](COPYRIGHT.md)。

GPL 是 [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 的许可证，flow 的代码源自 scx_flow。延迟关键程度评分的形式与 [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd) 中的相同。

贡献的内容按照其所更改部分的许可证接受。

本项目与 NVIDIA 没有关联。
