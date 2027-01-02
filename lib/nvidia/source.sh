# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Some distributions ship the core of the driver ready-built, as NVIDIA does, and
# only the interface to the kernel as source. The core with flow is then built
# from the source that NVIDIA published.

readonly SOURCE_URL=https://github.com/NVIDIA/open-gpu-kernel-modules/archive/refs/tags

# Writes the changes to the interface, with paths that fit its directory.
write_interface_patch() {
    awk '/^diff --git / { wanted = ($3 ~ "^a/kernel-open/") } wanted' "$(patch_file)" |
        sed -E 's#^(diff --git a/)kernel-open/(.* b/)kernel-open/#\1\2#; s#^(---|\+\+\+) ([ab])/kernel-open/#\1 \2/#' >"$1"
    [[ -s $1 ]]
}

# Leaves the core in nv-kernel.o_binary and the interface patch in interface.patch.
build_core() {
    local work=$1 archive=$DRIVER_VERSION.tar.gz fixes=()
    mapfile -t fixes < <(fixes_files)
    need_tools curl tar make gcc g++ patch xz || return 1

    say "Downloading the source of the driver from NVIDIA."
    curl -fsSL --retry 3 -o "$work/$archive" "$SOURCE_URL/$archive" ||
        { warn "The download failed."; return 1; }
    (cd "$work" && grep -F "  $archive" "$PATCHES/SHA256SUMS" | sha256sum --check --quiet --strict) ||
        { warn "The downloaded source is not the expected one."; return 1; }

    mkdir "$work/source" &&
        tar -xf "$work/$archive" -C "$work/source" --strip-components=1 &&
        cat "${fixes[@]}" "$(patch_file)" | patch -d "$work/source" -p1 --quiet ||
        { warn "The source could not be prepared."; return 1; }

    say "Building the core of the driver with flow. This can take a few minutes."
    make -C "$work/source/src/nvidia" -j"$(nproc)" >"$work/core.log" 2>&1 ||
        { tail -n 20 "$work/core.log" >&2; warn "The core of the driver could not be built."; return 1; }
    cp "$work"/source/src/nvidia/_out/Linux_x86_64/nv-kernel.o "$work/nv-kernel.o_binary" &&
        write_interface_patch "$work/interface.patch"
}
