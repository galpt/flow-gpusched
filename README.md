# flow-gpusched

| **English** | [Bahasa Indonesia](README_id_ID.md) | [简体中文](README_zh_CN.md) |
|---|---|---|

**flow-gpusched** makes Linux schedule graphics cards with the logic of [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19, a CPU scheduler. It consists of patches for two parts of the kernel:

| Part | Name in the script | Graphics cards |
|---|---|---|
| The open NVIDIA kernel driver | `nvidia` | NVIDIA |
| The GPU scheduler of Linux, also known as the DRM scheduler | `drm` | AMD, and others whose driver uses this scheduler |

By default, programs get the graphics card in turns or in the order in which they asked for it, and a program that draws little waits for those that draw a lot. The patches make the kernel decide which program goes first, and how much of the card it may take at once.

Programs are scored by how latency-critical they are. A program that draws briefly and often, such as a desktop, a video player, or a light game, gets its turn sooner than one that keeps the card busy.

> [!NOTE]
> The patches were tested on **two graphics cards** of one laptop, a GeForce RTX 3050 Laptop GPU and an AMD Radeon 680M. What was tested is described in [Verification](#verification).

> [!IMPORTANT]
> Avoid updating the NVIDIA driver once flow is installed in it. An update replaces the patched driver with the original one. See [Driver updates](#driver-updates).

## Contents

- [Comparison with the default behaviour](#comparison-with-the-default-behaviour)
- [Requirements](#requirements)
- [Installation](#installation)
  - [Checking whether flow is installed](#checking-whether-flow-is-installed)
  - [Uninstallation](#uninstallation)
  - [Driver updates](#driver-updates)
  - [Kernel updates](#kernel-updates)
  - [Turning flow off](#turning-flow-off)
  - [Test version with video memory management](#test-version-with-video-memory-management)
- [Design](#design)
  - [NVIDIA driver](#nvidia-driver)
  - [GPU scheduler of Linux](#gpu-scheduler-of-linux)
  - [How the kernel is patched](#how-the-kernel-is-patched)
- [Verification](#verification)
- [Limitations](#limitations)
- [See also](#see-also)
- [License](#license)

## Comparison with the default behaviour

The tables show how long a light program waited for each of its pictures. It needed 4 ms of the graphics card per picture and drew 60 of them per second, next to programs that drew as fast as they could. A picture is late if it took longer than the 16.7 ms until the next one was due.

NVIDIA GeForce RTX 3050 Laptop GPU, driver 620.85.02:

| Next to | Median wait, flow | Median wait, default | Late pictures, flow | Late pictures, default |
|---|---|---|---|---|
| One program with 12 ms per picture | 5.8 ms | 10.5 ms | 0.3% | 0% |
| Three programs with 12, 30, and 100 ms per picture | 12.7 ms | 146.8 ms | 23% | 97% |

AMD Radeon 680M, Linux 7.3.9:

| Next to | Median wait, flow | Median wait, default | Late pictures, flow | Late pictures, default |
|---|---|---|---|---|
| One program with 12 ms per picture | 22.3 ms | 39.6 ms | 95% | 99% |
| One program with 100 ms per picture | 164 ms | 338 ms | 56% | 100% |
| Three programs with 12, 30, and 100 ms per picture | 23 ms | 455 ms | 90% | 100% |

The two tables cannot be compared with each other. The AMD chip is slower than the times in the table suggest, as the light program waited 7.6 ms there even when it was alone. It also has to finish a picture before it can start with another one, which the NVIDIA card does not. Most pictures were therefore still late, but they were ready up to 20 times sooner.

The gain has a price, as the heavy programs together drew less while the light one got its pictures sooner. Next to the light program, the one with 12 ms per picture drew 44 instead of 50 pictures per second on the AMD chip.

## Requirements

The script works on x86-64 computers. Each part of the project has its own requirements, and either one can be used without the other.

For the NVIDIA driver:

- A graphics card that the open driver supports, which is the GeForce GTX 16 series, the GeForce RTX 20 series, or newer
- The driver version **620.85.02**, from one of these packages:

| Distribution | Driver package |
|---|---|
| CachyOS, Arch Linux, and distributions based on it | `nvidia-open-dkms` |
| Fedora 44 | `akmod-nvidia` from [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) |
| Ubuntu 24.04 and 26.04 | `nvidia-dkms-620-open` |

CachyOS also offers drivers that are already built for its kernels, in packages such as `linux-cachyos-nvidia-open`. The package `nvidia-open` of Arch Linux is of the same kind. Flow cannot be added to those. The script therefore replaces them with `nvidia-open-dkms`, which builds the same version of the driver on the computer, and with the headers of the kernels. It asks before it does so, and puts the ready-built driver back if something fails. Debian 13 is not supported, since its driver is an older version.

For the GPU scheduler of Linux:

- A graphics card whose driver uses it, such as `amdgpu` for AMD graphics cards
- **Linux 7.3** or **7.4**, with the headers of the kernel
- DKMS, `patch`, and `make`, for which the packages are `dkms`, `patch`, and `make`

Arch Linux, CachyOS, and Fedora 44 have such a kernel. Those of Ubuntu 24.04, Ubuntu 26.04, and Debian 13 are older. If Secure Boot is on, the key with which DKMS signs modules has to be enrolled.

Systems with a read-only image, such as Fedora Silverblue and Bazzite, are not supported.

## Installation

```sh
git clone https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

The script shows what it is going to do, and asks before it changes something. It adds flow to each of the two parts that the computer uses, for every installed kernel that is supported and has its headers. If that fails, it goes back to the original. Flow starts with the next restart of the computer.

To choose one part, its name can be added, as in `sudo ./flow-gpusched.sh install drm`. The same works for `status` and `uninstall`.

For the NVIDIA driver on Fedora and Ubuntu, the script also downloads the source of the driver from NVIDIA, about 25 MB, and compares it with a known checksum.

On a laptop with a Ryzen 7 6800H and one kernel, the GPU scheduler was installed in about 20 seconds, and compiling the NVIDIA driver took about one minute. It takes longer with a slower processor, and with each further kernel. Uninstalling the NVIDIA part should take about as long as installing it, since the original driver is compiled again.

### Checking whether flow is installed

```sh
./flow-gpusched.sh status
```

This works without root access, and changes nothing. The output on a computer where flow is running looks like this:

```
== NVIDIA driver ==
Running driver:    620.85.02, with flow 5.3.19-r2, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r2
Flow is installed and running.

== GPU scheduler of Linux ==
Running scheduler:   with flow 5.3.19-r2, turned on, used by amdgpu
Installed scheduler:
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r2
Flow is installed and running.
```

The answer comes from the driver and the scheduler themselves, and not from a note that the installation left behind. What is *running* is in use now, and tells its version of flow in `/proc/driver/nvidia/flow` and `/sys/module/gpu_sched/version`. What is *installed* is what the next restart will use, and the lines below it show for each kernel whether its file contains flow. The two differ between an installation and the restart after it.

The number after `5.3.19`, the version of scx_flow, counts the releases of each part on its own, so the two parts can have different ones.

For use in other scripts, the exit status is 0 if flow is installed, 3 if it is not, and 4 if it is only installed in part or in another version. A part that is not supported on the computer does not count.

`install` and `uninstall` make the same check first. They change nothing if flow is already installed, or not there.

### Uninstallation

```sh
sudo ./flow-gpusched.sh uninstall
```

The script builds the original NVIDIA driver again, puts the original GPU scheduler back, and removes everything that it added. The originals start with the next restart of the computer.

If the script replaced a ready-built NVIDIA driver, it puts that one back. DKMS and the headers of the kernels stay installed, as other drivers can need them. If there is a kernel for which it did not replace a driver, such as one that was installed later, `nvidia-open-dkms` stays as well, without flow.

### Driver updates

**Avoid updating the NVIDIA driver while flow is installed in it.** The patch is made for one version of the driver. When the distribution installs a newer one, the patched driver is replaced with the original driver, and the graphics card is used without flow. The computer keeps working, and `./flow-gpusched.sh status` shows that flow is gone.

To get flow for a newer driver version, please [open an issue](https://github.com/galpt/flow-gpusched/issues/new/choose) instead, and ask for that version to be supported. The same goes for a Linux distribution that is not in the table in [Requirements](#requirements).

The driver packages can be kept from being updated. All packages of the driver have to stay at the same version.

| Distribution | How to keep the driver |
|---|---|
| CachyOS, Arch Linux | Add the driver packages, such as `nvidia-open-dkms` and `nvidia-utils`, to `IgnorePkg` in `/etc/pacman.conf` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold` with the names of the installed `nvidia` and `libnvidia` packages |

> [!TIP]
> On CachyOS and Arch Linux, one line in the `[options]` section of `/etc/pacman.conf` is enough. `sudo pacman -Syu` then skips these packages, and updates everything else, including the kernel. If `lib32-nvidia-utils` or `nvidia-settings` is installed, it has to be added to the line.
>
> ```
> IgnorePkg = nvidia-open-dkms nvidia-utils
> ```

Driver updates can also fix security problems, and an old driver may not build for a much newer kernel. The driver should therefore not be held back for longer than it takes until the newer version is supported.

### Kernel updates

A new kernel is not a problem for the NVIDIA driver. The distribution builds the driver for it with flow, as long as the headers of that kernel are installed.

The same goes for the GPU scheduler with a newer version of Linux 7.3 or 7.4. A kernel of a later series, such as 7.5, is used with the scheduler that it came with, and `./flow-gpusched.sh status` shows that it is not supported. To get flow for it, please [open an issue](https://github.com/galpt/flow-gpusched/issues/new/choose).

### Turning flow off

Flow can be turned off without removing it.

For the GPU scheduler of Linux, the kernel option `gpu_sched.sched_policy=1` selects the default scheduler. It can also be typed in the boot menu for a single start, which helps if the screen stays black.

For the NVIDIA driver, the following file turns flow off from the next restart on:

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

If the initramfs of the computer contains the NVIDIA driver, it has to be built again afterwards. Deleting the file turns flow on again. Distributions that set `NVreg_RegistryDwords` themselves need the setting added to theirs, separated by a semicolon.

### Test version with video memory management

The branch [`smarter-vram-management`](https://github.com/galpt/flow-gpusched/tree/smarter-vram-management) also manages the video memory of NVIDIA graphics cards, for games that need more of it than the card has. It is not part of the main branch yet, since it has only been measured with one game, in which it gained little. Its readme describes how it works and what was measured.

```sh
git switch smarter-vram-management
sudo ./flow-gpusched.sh install
```

The way back is the same with `git switch main`. Each change takes effect with the next restart of the computer.

## Design

### NVIDIA driver

The graphics card switches between groups of channels, through which programs send their work. A group is to the card what a task is to a CPU. Flow reads from a log of the card when each group started and stopped, and derives from it how often the group wakes up and how long it runs. That gives its latency-criticality score.

The firmware of the card still picks the next group by itself. About every 10 ms, flow chooses anew how the groups take turns, and tells the firmware what changed:

- A latency-critical group that needs the card only briefly is in every round, and may finish its work.
- Groups that keep the card busy take turns with each other while such a group is there. Their turn is as short as 0.5 ms, and the card may interrupt them in the middle of a picture.
- Without a latency-critical group, the groups share the card evenly.

A group whose program chose its own settings is left alone.

A program that was interrupted in the middle of a picture is shut down by the graphics card if the computer is suspended at that moment. This also happens with the original driver when a program asks for such interruptions itself. Before a suspend, flow therefore waits until the card has finished the pictures it was asked for, for a second at most.

### GPU scheduler of Linux

Drivers such as `amdgpu` hand their jobs to a scheduler that they share, the module `gpu-sched`. By default, it sends the jobs to the card in the order in which they arrived, and always keeps a second one waiting there. The card does not interrupt a job for another one, so a light program waits for all that was sent before its own.

A program that sends jobs is to this scheduler what a task is to a CPU. Flow changes two things:

- The job of a latency-critical program goes first. The others follow by their virtual deadline, and a program that has waited for too long gets its turn in between.
- While a latency-critical program is active, the others may not send a job in advance, unless the card has less than 0.5 ms of work left. The same goes for programs that compute for long while there is one that does not.

A job is always sent if the card has none, so the card does not idle while there is work. Jobs of the kernel itself keep their order. Flow is a new policy of the scheduler, next to the ones that it has.

Before a suspend, `amdgpu` waits for the jobs that are on the card, but not for those that still wait in the scheduler. These can reach the card while it is being switched off. Flow therefore lets the scheduler finish all waiting jobs first, after the programs have been stopped, and before any device is suspended. This also applies when another policy is selected. If the card still has work after 10 seconds, the suspend is cancelled, and the computer stays on.

The drivers `xe` and `nouveau` use a scheduler of their own for each program, so flow can do little there. The driver `i915` does not use this scheduler.

### How the kernel is patched

`patches/nvidia` has a patch for each supported version of the driver. In these patches, flow is in its own files, `flow_calc.h` for the formulas, `flow_policy.c` for the decisions, and `kernel_graphics_flow.c` for the connection to the driver.

`patches/nvidia/fixes` has fixes for errors of the driver itself that NVIDIA has not released yet. The errors appear mostly in games, and when the memory of the card is almost full, and users of many graphics cards [reported them to NVIDIA](https://github.com/NVIDIA/open-gpu-kernel-modules/issues/1540). For 620.85.02, there are four fixes:

| Fix | Error | Author |
| --- | --- | --- |
| `1-failed-mappings.patch` | The whole desktop freezes, or the kernel crashes, after a mapping of memory has failed | [Bruno Magalhães](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542) |
| `2-partial-unmaps.patch` | `Failed to insert new mapping node` in the kernel log, after a program has unmapped a part of its memory | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1705) |
| `3-shifted-unmaps.patch` | `can't update VA space for mapping`, after a request to unmap memory with an address that is slightly too high | [yzhelezko](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1706) |
| `4-replaced-mappings.patch` | `can't update VA space for mapping`, when the same memory is mapped again with other flags | flow-gpusched, from [a trace by Fardouk-14](https://github.com/NVIDIA/open-gpu-kernel-modules/pull/1542#issuecomment-8255828975) |

The script leaves a fix out if the source of the distribution already has it, as CachyOS has for the first one.

`patches/linux` has a patch for each supported series of Linux, and `sources` has the files of the scheduler that it applies to, as they were published with Linux 7.3.11 and 7.4. Flow is in `sched_flow_calc.h` for the formulas, `sched_flow.c` for the decisions, and `sched_suspend.c` for the work before a suspend. The structures that drivers share with the scheduler stay the same, so only the scheduler has to be built, and not the whole kernel. The build stops if a kernel has different ones.

The script does not change the source in the NVIDIA driver package. What it adds depends on how the distribution builds the driver:

- With DKMS, the file `/etc/dkms/nvidia-620.85.02.conf` applies the patch at each build of this version.
- With akmods, the link `/usr/src/akmods/nvidia-kmod.latest` points to a changed copy of the driver package.

The GPU scheduler of Linux is a DKMS package of its own, `flow-gpu-sched`. DKMS keeps the original module, and puts it back when the package is removed.

The other files for the NVIDIA driver are in `/usr/src/flow-gpusched`. Some distributions ship the core of that driver without its source. The script then builds the core from the source that NVIDIA published for the same version.

## Verification

The following was checked on a laptop with a GeForce RTX 3050 Laptop GPU, an AMD Radeon 680M that draws the desktop, CachyOS, and Linux 7.3.9.

- The figures in [Comparison with the default behaviour](#comparison-with-the-default-behaviour) were the same for the NVIDIA card after it had been asleep, and in a second run on the AMD chip.
- Programs that drew on the NVIDIA card during a suspend continued afterwards, next to two and three heavy programs.
- The script installed flow, and the driver and the scheduler ran with it after a restart.
- The kernel log had no error from flow or the graphics cards in these tests.
- The decisions for the NVIDIA driver passed 7.2 million random steps on a computer without a graphics card, in which memory ran out and calls to the firmware failed at random.

The GPU scheduler of Linux was also tested in virtual machines with a simulated graphics card. The kernel's own tests for it passed on Linux 7.3.9 and 7.4, and programs that came, went, and were killed at random lost no job. The checks of the kernel for memory and locks reported nothing about flow. One of the kernel's own tests has a memory error on both, with and without flow. The modules for CachyOS's packages of Linux 7.4-rc7 ran there as well.

The script was tested in containers with Arch Linux, CachyOS, Fedora 44, Ubuntu 24.04, and Ubuntu 26.04. There, both parts were built and installed with flow and removed again as far as the distribution is supported, and all files were the same afterwards. A failed build, an interrupted installation, an update of the driver, and a new kernel were tried as well, although not on every distribution. On Arch Linux and CachyOS, the ready-built NVIDIA driver was replaced and put back, and on CachyOS also after a failure and an interruption. What was built there was not started on a graphics card.

The fix for freezes was checked with the test of its author, which runs the code of the driver without a graphics card. The test never ended with the original source of 620.85.02, and passed with the fix. The other fixes were checked on the GeForce RTX 3050 Laptop GPU with a program that sends the driver the requests that led to the errors. The driver carried them out, and still refused those that must fail. A game then ran for 15 minutes, for more than four of them with the memory of the card almost full, and the kernel log had none of the errors.

With flow 5.3.19-r2 in the GPU scheduler of Linux, the laptop slept and woke up normally four times out of four while programs of 4, 12, and 100 ms per picture kept the AMD chip fully busy. The programs continued afterwards, and the waits were the same. With the release before it, 5.3.19-r1, the laptop did not wake up from the same test, neither with flow nor with the default policy of the patched scheduler, `gpu_sched.sched_policy=1`. The scheduler without the patch has not been tested in this way. In the virtual machines, jobs reached the simulated card while it was switched off without this change, and none did with it.

Hibernation, computers with several NVIDIA cards, programs that compute with CUDA, and other drivers than `amdgpu` have not been tested.

## Limitations

- The patches have only been used with two graphics cards.
- The fixes in `patches/nvidia/fixes` cover the known causes of the errors above. Other causes are possible. An issue with the kernel log helps to find them.
- The suspend of a computer whose AMD graphics card is busy has only been tested on one laptop. Without flow, or with 5.3.19-r1, it is safer to close games and other programs that draw a lot before a suspend.
- Flow cannot shorten a step of a picture that the card does not interrupt. With the GPU scheduler of Linux, that is a whole job. Next to heavy programs, pictures of a light program can therefore still be late.
- On an NVIDIA card, a program that has more than a second of work waiting when the computer is suspended can be shut down afterwards.
- On an NVIDIA card, a program that allows interruptions for itself, without choosing its turns, can get the setting twice. In tests with programs that chose both, an earlier version made such programs hang when they were closed.

## See also

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), the CPU scheduler that flow comes from
- [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag), flow as the CPU scheduler of a router
- [ultra-kernel-reno5f](https://github.com/galpt/ultra-kernel-reno5f), flow for the CPU and the graphics chip of a phone
- [NVIDIA Linux open GPU kernel module source](https://github.com/NVIDIA/open-gpu-kernel-modules)
- [DRM GPU scheduler](https://docs.kernel.org/gpu/drm-mm.html#gpu-scheduler) in the documentation of Linux

## License

This project is distributed under two licenses, each for its own part:

- The code of flow and everything else in this repository is under the GNU General Public License, version 2 only ([LICENSE-GPL](LICENSE-GPL)).
- The lines of the NVIDIA driver in the patches, and the files and lines of the GPU scheduler of Linux, are under the MIT License ([LICENSE-MIT](LICENSE-MIT)).

The [SPDX](https://spdx.dev) license identifier of the patches is `GPL-2.0-only AND MIT`. A driver or a scheduler that was built with flow contains both parts, and has to be passed on under the GPL. See [COPYRIGHT.md](COPYRIGHT.md) for details.

The GPL is the license of [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), from which the code of flow is derived. The latency-criticality score has the shape of the one in [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd).

Contributions are accepted under the same licenses as the part that they change. See [CONTRIBUTING.md](CONTRIBUTING.md) for how to contribute.

This project is not affiliated with NVIDIA or AMD.
