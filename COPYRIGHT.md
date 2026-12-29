# Licensing information

## Short version for non-lawyers

flow is licensed under version 2 of the GNU General Public License (GPL), and the parts of the NVIDIA driver in the patches under the MIT License. Both licenses apply, each to its own part. A driver that is built with flow contains both parts, and has to be passed on under the GPL, version 2, with the notices of NVIDIA kept.

## Longer version

Copyright (c) 2026 Galih Tama. Copyrights in this project are retained by its contributors.

Except as otherwise noted below or in individual files, this project is licensed under the GNU General Public License, version 2 only ([LICENSE-GPL](LICENSE-GPL) or https://www.gnu.org/licenses/old-licenses/gpl-2.0.html).

Its code is derived from [scx_flow](https://github.com/galpt/scx_flow_new), which is under the same license. The latency-criticality score has the shape of the one in [scx_lavd](https://github.com/sched-ext/scx/tree/main/scheds/rust/scx_lavd), which is under the same license as well.

The patches in `patches/nvidia` change files of the [NVIDIA Linux open GPU kernel modules](https://github.com/NVIDIA/open-gpu-kernel-modules), and contain lines of them. These files are Copyright (c) 1997-2026 NVIDIA CORPORATION & AFFILIATES, and licensed under the MIT License ([LICENSE-MIT](LICENSE-MIT) or https://opensource.org/license/mit). The changes leave their notices in place. The files that the patches add are part of flow, and say so in their first lines.

The licenses of all files are tracked with [REUSE](https://reuse.software), in [REUSE.toml](REUSE.toml) and in the first lines of each file. `LICENSES` contains the text of each license.
