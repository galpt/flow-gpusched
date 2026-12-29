# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# The backend for akmods, which Fedora uses. It builds the source package that the
# link nvidia-kmod.latest points to. Flow makes the link point to a changed copy,
# and an update of the driver sets the link anew.

readonly AKMODS_LINK=/usr/src/akmods/nvidia-kmod.latest

akmods_package() { basename "$(readlink "$AKMODS_LINK")"; }
akmods_original() { printf '/usr/src/akmods/%s' "$(akmods_package)"; }

akmods_present() { command -v akmods >/dev/null && [[ -L $AKMODS_LINK ]]; }

akmods_version() { akmods_package | sed -nE 's/^nvidia-kmod-([0-9.]+)-.*/\1/p'; }

akmods_describe() { printf 'akmods'; }

# The package holds both drivers and picks one by the graphics card.
akmods_is_open() {
    local license
    license=$(modinfo -F license nvidia 2>/dev/null)
    [[ $license != NVIDIA ]]
}

akmods_is_set_up() { [[ $(readlink "$AKMODS_LINK" 2>/dev/null) == "$STORE"/* ]]; }

akmods_kernels() {
    local directory kernel
    for directory in /lib/modules/*/extra/nvidia; do
        kernel=$(basename "${directory%/extra/nvidia}")
        [[ -d $directory ]] && can_build_for "$kernel" && printf '%s\n' "$kernel"
    done
}

akmods_prepare() {
    local work=$1 spec
    need_tools rpm rpmbuild || return 1
    [[ -f $(akmods_original) ]] || { warn "$(akmods_original) is missing."; return 1; }
    build_core "$work" || return 1

    rpm -i --define "_topdir $work/rpm" "$(akmods_original)" 2>/dev/null
    spec=$work/rpm/SPECS/nvidia-kmod.spec
    [[ -f $spec ]] || { warn "$(akmods_original) could not be unpacked."; return 1; }
    cp "$work/interface.patch" "$work/rpm/SOURCES/flow-gpusched.patch" &&
        cp "$work/nv-kernel.o_binary" "$work/rpm/SOURCES/flow-gpusched-nv-kernel.o_binary" || return 1

    # The changes go in once the package has chosen a driver, before it copies that.
    awk '
        /^Source11:/ {
            print "Source900:     flow-gpusched.patch"
            print "Source901:     flow-gpusched-nv-kernel.o_binary"
            sources++
        }
        /^for kernel_version +in / && !steps {
            print "grep -q \"Dual MIT/GPL\" kernel/nvidia/nv.c || { echo \"flow needs the open driver\"; exit 1; }"
            print "patch -d kernel -p1 < %{SOURCE900}"
            print "cp %{SOURCE901} kernel/nvidia/nv-kernel.o_binary"
            print ""
            steps++
        }
        { print }
        END { exit !(sources == 1 && steps == 1) }
    ' "$spec" >"$spec.new" && mv "$spec.new" "$spec" ||
        { warn "The driver package is not built the way it is expected to be."; return 1; }

    rpmbuild -bs --nodeps --define "_topdir $work/rpm" "$spec" >"$work/package.log" 2>&1 &&
        [[ -f $work/rpm/SRPMS/$(akmods_package) ]] ||
        { tail -n 20 "$work/package.log" >&2; warn "The changed driver package could not be made."; return 1; }
}

akmods_set_up() {
    local package
    package=$(akmods_package)
    mkdir -p "$STORE" &&
        install -m 0644 "$1/rpm/SRPMS/$package" "$STORE/$package" &&
        ln -sfn "$STORE/$package" "$AKMODS_LINK"
}

akmods_remove() { ! akmods_is_set_up || ln -sfn "$(akmods_package)" "$AKMODS_LINK"; }

akmods_rebuild() { akmods --force --rebuild --akmod nvidia --kernels "$1"; }
