# flow-gpusched

| **English** | [Bahasa Indonesia](README_id_ID.md) | [简体中文](README_zh_CN.md) |
|---|---|---|

**flow-gpusched** is a patch for the open NVIDIA kernel driver. By default, the firmware of the graphics card gives the programs that draw on it equal turns, and a program that draws little waits for those that draw a lot. The patch makes the driver decide how long and how often each program may run, with the logic of [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19) 5.3.19, a CPU scheduler.

Programs are scored by how latency-critical they are. A program that draws briefly and often, such as a desktop, a video player, or a light game, gets its turn sooner, and one that keeps the card busy is interrupted for it.

The project is a sibling of [flow-cpusched-mi4ag](https://github.com/galpt/flow-cpusched-mi4ag) and [flow-cpusched-reno5f](https://github.com/galpt/flow-cpusched-reno5f), which bring the same logic to the CPU scheduler of a router and a phone. Patches for AMD graphics cards are planned.

> [!NOTE]
> The patch was tested on **one graphics card**, a GeForce RTX 3050 Laptop GPU. What was tested is described in [Verification](#verification).

> [!IMPORTANT]
> Avoid updating the NVIDIA driver once flow is installed. An update replaces the patched driver with the original one. See [Driver updates](#driver-updates).

## Contents

- [Comparison with the default behaviour](#comparison-with-the-default-behaviour)
- [Requirements](#requirements)
- [Installation](#installation)
  - [Checking whether flow is installed](#checking-whether-flow-is-installed)
  - [Uninstallation](#uninstallation)
  - [Driver updates](#driver-updates)
  - [Turning flow off](#turning-flow-off)
- [Design](#design)
  - [Suspend](#suspend)
  - [How the driver is patched](#how-the-driver-is-patched)
- [Verification](#verification)
- [Limitations](#limitations)
- [See also](#see-also)
- [License](#license)

## Comparison with the default behaviour

The table shows how long a light program waited for each of its pictures. It needed 4 ms of the graphics card per picture and drew 60 of them per second, next to programs that drew as fast as they could. It was measured on a GeForce RTX 3050 Laptop GPU with the driver 620.85.02.

| Next to | Median wait, flow | Median wait, default | Late pictures, flow | Late pictures, default |
|---|---|---|---|---|
| One program with 12 ms per picture | 5.8 ms | 10.5 ms | 0.3% | 0% |
| Three programs with 12, 30, and 100 ms per picture | 12.7 ms | 146.8 ms | 23% | 97% |

A picture is late if it took longer than the 16.7 ms until the next one was due. The gain has a price, as the three heavy programs together drew less while the light one got its pictures in time.

## Requirements

- A graphics card that NVIDIA's open kernel driver supports, which is the GeForce GTX 16 series, the GeForce RTX 20 series, or newer
- An x86-64 computer
- The driver version **620.85.02**, from one of these packages:

| Distribution | Driver package |
|---|---|
| CachyOS, Arch Linux, and distributions based on it | `nvidia-open-dkms` |
| Fedora 44 | `akmod-nvidia` from [RPM Fusion](https://rpmfusion.org/Howto/NVIDIA) |
| Ubuntu 24.04 and 26.04 | `nvidia-dkms-620-open` |

CachyOS also offers drivers that are already built for its kernels, in packages such as `linux-cachyos-nvidia-open`. Flow cannot be added to those, so `nvidia-open-dkms` has to be installed in their place. Debian 13 is not supported, since its driver is an older version. Systems with a read-only image, such as Fedora Silverblue and Bazzite, are not supported either.

## Installation

```sh
git clone https://github.com/galpt/flow-gpusched.git
cd flow-gpusched
sudo ./flow-gpusched.sh install
```

The script shows what it is going to do, and asks before it changes something. It builds the driver again with flow, for every installed kernel that has the driver and its headers. If that fails, it goes back to the original driver. Flow starts with the next restart of the computer.

On Fedora and Ubuntu, the script also downloads the source of the driver from NVIDIA, about 25 MB, and compares it with a known checksum.

### Checking whether flow is installed

```sh
./flow-gpusched.sh status
```

This works without root access, and changes nothing. The output on a computer where flow is running looks like this:

```
Running driver:    620.85.02, with flow 5.3.19-r1, turned on
Installed driver:  620.85.02, built by DKMS
  Linux 7.3.9-1.1-devario-dev: with flow 5.3.19-r1

Flow is installed and running.
```

The answer comes from the driver itself, and not from a note that the installation left behind. The *running driver* is the one that is in use now, which tells its version of flow in `/proc/driver/nvidia/flow`. The *installed driver* is the one that the next restart will use, and the lines below it show for each kernel whether its driver file contains flow. The two differ between an installation and the restart after it.

For use in other scripts, the exit status is 0 if flow is installed, 3 if it is not, and 4 if it is only installed in part or for another version of the driver.

`install` and `uninstall` make the same check first. They change nothing if flow is already installed, or not there.

### Uninstallation

```sh
sudo ./flow-gpusched.sh uninstall
```

The script builds the original driver again and removes everything that it added. The original driver starts with the next restart of the computer.

### Driver updates

**Avoid updating the NVIDIA driver while flow is installed.** The patch is made for one version of the driver. When the distribution installs a newer one, the patched driver is replaced with the original driver, and the graphics card is used without flow. The computer keeps working, and `./flow-gpusched.sh status` shows that flow is gone.

To get flow for a newer driver version, please [open an issue](https://github.com/galpt/flow-gpusched/issues/new/choose) instead, and ask for that version to be supported. The same goes for a Linux distribution that is not in the table in [Requirements](#requirements).

A new kernel is not a problem. The distribution builds the driver for it with flow, as long as the headers of that kernel are installed.

The driver packages can be kept from being updated. All packages of the driver have to stay at the same version.

| Distribution | How to keep the driver |
|---|---|
| CachyOS, Arch Linux | Add the driver packages, such as `nvidia-open-dkms` and `nvidia-utils`, to `IgnorePkg` in `/etc/pacman.conf` |
| Fedora | `sudo dnf versionlock add 'akmod-nvidia*' 'xorg-x11-drv-nvidia*'` |
| Ubuntu | `sudo apt-mark hold` with the names of the installed `nvidia` and `libnvidia` packages |

Driver updates can also fix security problems, and an old driver may not build for a much newer kernel. The driver should therefore not be held back for longer than it takes until the newer version is supported.

### Turning flow off

Flow can be turned off without removing it. The following file does so from the next restart on:

```sh
echo 'options nvidia NVreg_RegistryDwords="RMFlowSched=0"' | sudo tee /etc/modprobe.d/flow-gpusched.conf
```

If the initramfs of the computer contains the NVIDIA driver, it has to be built again afterwards. Deleting the file turns flow on again. Distributions that set `NVreg_RegistryDwords` themselves need the setting added to theirs, separated by a semicolon.

## Design

The graphics card switches between groups of channels, through which programs send their work. A group is to the card what a task is to a CPU. Flow reads from a log of the card when each group started and stopped, and derives from it how often the group wakes up and how long it runs. That gives its latency-criticality score.

The firmware of the card still picks the next group by itself. About every 10 ms, flow chooses anew how the groups take turns, and tells the firmware what changed:

- A latency-critical group that needs the card only briefly is in every round, and may finish its work.
- Groups that keep the card busy take turns with each other while such a group is there. Their turn is as short as 0.5 ms, and the card may interrupt them in the middle of a picture.
- Without a latency-critical group, the groups share the card evenly.

A group whose program chose its own settings is left alone.

### Suspend

A program that was interrupted in the middle of a picture is shut down by the graphics card if the computer is suspended at that moment. This also happens with the original driver when a program asks for such interruptions itself. Before a suspend, flow therefore waits until the card has finished the pictures it was asked for, for a second at most.

### How the driver is patched

`patches/nvidia` has a patch for each supported version of the driver. Flow is in its own files, `flow_calc.h` for the formulas, `flow_policy.c` for the decisions, and `kernel_graphics_flow.c` for the connection to the driver.

The script does not change the source in the driver package. What it adds depends on how the distribution builds the driver:

- With DKMS, the file `/etc/dkms/nvidia-620.85.02.conf` applies the patch at each build of this version.
- With akmods, the link `/usr/src/akmods/nvidia-kmod.latest` points to a changed copy of the driver package.

Its other files are in `/usr/src/flow-gpusched`. Some distributions ship the core of the driver without its source. The script then builds the core from the source that NVIDIA published for the same version.

## Verification

The following was checked on a laptop with a GeForce RTX 3050 Laptop GPU, CachyOS, and Linux 7.3.9.

- The figures in [Comparison with the default behaviour](#comparison-with-the-default-behaviour) were the same after the card had been asleep.
- Programs that drew during a suspend continued afterwards, next to two and three heavy programs.
- The script installed flow, and the driver ran with it after a restart.
- The kernel log had no error from flow or the graphics card in these tests.
- The decisions passed 7.2 million random steps on a computer without a graphics card, in which memory ran out and calls to the firmware failed at random.

The script was tested in containers with Arch Linux, Fedora 44, Ubuntu 24.04, and Ubuntu 26.04. There, the driver was built and installed with flow and without it, and all files of the driver package were the same afterwards. A failed build, an interrupted installation, an update of the driver, and a new kernel were tried as well, although not on every distribution. The drivers built there were not started on a graphics card.

Hibernation, computers with several NVIDIA cards, and programs that compute with CUDA have not been tested.

## Limitations

- The patch has only been used with one graphics card.
- It cannot shorten a single step of a picture that the card does not interrupt. Next to very heavy programs, some pictures of a light program are therefore still late.
- A program that has more than a second of work waiting when the computer is suspended can be shut down afterwards.
- A program that allows interruptions for itself, without choosing its turns, can get the setting twice. In tests with programs that chose both, an earlier version made such programs hang when they were closed.

## See also

- [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), the CPU scheduler that flow comes from
- [NVIDIA Linux open GPU kernel module source](https://github.com/NVIDIA/open-gpu-kernel-modules)

## License

This project is distributed under two licenses, each for its own part:

- The code of flow and everything else in this repository is under the GNU General Public License, version 2 only ([LICENSE-GPL](LICENSE-GPL)).
- The lines of the NVIDIA driver in the patches are under the MIT License ([LICENSE-MIT](LICENSE-MIT)).

The [SPDX](https://spdx.dev) license identifier of the patches is `GPL-2.0-only AND MIT`. A driver that was built with flow contains both parts, and has to be passed on under the GPL. See [COPYRIGHT.md](COPYRIGHT.md) for details.

The GPL is the license of [scx_flow](https://github.com/galpt/scx_flow_new/tree/archive/5.3.19), from which the code of flow is derived. The latency-criticality score has the shape of the one in [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd).

Contributions are accepted under the same licenses as the part that they change.

This project is not affiliated with NVIDIA.
