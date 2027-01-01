# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# The backend for DKMS. It reads /etc/dkms/nvidia-VERSION.conf after the
# configuration of the driver package, so nothing in the package has to change,
# and a newer driver is built without the file.

readonly DKMS_MARK='# Written by flow-gpusched'

dkms_config() { printf '/etc/dkms/nvidia-%s.conf' "$DRIVER_VERSION"; }
dkms_tree() { printf '/usr/src/nvidia-%s' "$DRIVER_VERSION"; }

# The newest version, should an older one be left over
dkms_version() {
    dkms status nvidia 2>/dev/null | sed -nE 's#^nvidia[/,] ?([0-9.]+)[,: ].*#\1#p' | sort -V | tail -n 1
}

dkms_present() { command -v dkms >/dev/null && [[ -n $(dkms_version) ]]; }

dkms_describe() { printf 'DKMS'; }

# The full source has the interface in kernel-open, and the ready-built core comes
# without that directory.
dkms_has_full_source() { [[ -d $(dkms_tree)/src/nvidia ]]; }

dkms_interface() {
    if dkms_has_full_source; then printf '%s/kernel-open' "$(dkms_tree)"; else dkms_tree; fi
}

dkms_is_open() { grep -q 'MODULE_LICENSE("Dual MIT/GPL")' "$(dkms_interface)/nvidia/nv.c" 2>/dev/null; }

dkms_is_set_up() { grep -qF "$DKMS_MARK" "$(dkms_config)" 2>/dev/null; }

# DKMS forgets a kernel when a build for it fails or is interrupted, but the driver
# that it installed there before stays.
dkms_kernels() {
    local kernel
    while read -r kernel; do
        can_build_for "$kernel" && printf '%s\n' "$kernel"
    done < <({
        dkms status "nvidia/$DRIVER_VERSION" 2>/dev/null |
            sed -nE 's#^nvidia[/,] ?[0-9.]+, ([^,]+), [^:]+: (built|installed).*#\1#p'
        compgen -G '/lib/modules/*/updates/dkms/nvidia.ko*' | cut -d / -f 4
        compgen -G '/lib/modules/*/extra/nvidia.ko*' | cut -d / -f 4
    } | sort -u)
}

# Some distributions add the same fixes to the source, and an update of the package
# can bring them, so each build looks whether they are still needed.
dkms_fix_steps() {
    local fix="patch -p1 --forward --fuzz=0" file
    for file in "$@"; do
        file=$STORE/fixes/$(basename "$file")
        printf '{ ! %s --dry-run < %s >/dev/null || %s < %s; } && ' "$fix" "$file" "$fix" "$file"
    done
}

dkms_prepare() {
    local work=$1 steps fixes=()
    if [[ -e $(dkms_config) ]] && ! dkms_is_set_up; then
        warn "$(dkms_config) exists already and is not from flow-gpusched."
        return 1
    fi

    if dkms_has_full_source; then
        need_tools patch || return 1
        cp "$(patch_file)" "$work/driver.patch"
        mapfile -t fixes < <(fixes_files)
        mkdir "$work/fixes" || return 1
        [[ ${#fixes[@]} -eq 0 ]] || cp -t "$work/fixes" "${fixes[@]}" || return 1
        steps="$(dkms_fix_steps "${fixes[@]}")patch -p1 < $STORE/driver.patch"
    else
        build_core "$work" || return 1
        mv "$work/interface.patch" "$work/driver.patch"
        steps="patch -p1 < $STORE/driver.patch && cp $STORE/nv-kernel.o_binary nvidia/nv-kernel.o_binary"
    fi
    patch -d "$(dkms_tree)" -p1 --dry-run --quiet <"$work/driver.patch" ||
        { warn "The patch does not fit the source in $(dkms_tree)."; return 1; }

    cat >"$work/dkms.conf" <<END
$DKMS_MARK $FLOW_VERSION
MAKE[0]="{ $steps; } || exit 1; \${MAKE[0]}"
END
}

dkms_set_up() {
    local work=$1 file
    mkdir -p "$STORE" /etc/dkms || return 1
    for file in driver.patch nv-kernel.o_binary; do
        [[ ! -e $work/$file ]] || install -m 0644 "$work/$file" "$STORE/$file" || return 1
    done
    rm -rf "${STORE:?}/fixes"
    for file in "$work"/fixes/*.patch; do
        [[ ! -e $file ]] || install -D -m 0644 -t "$STORE/fixes" "$file" || return 1
    done
    install -m 0644 "$work/dkms.conf" "$(dkms_config)"
}

dkms_remove() { ! dkms_is_set_up || rm -f "$(dkms_config)"; }

# The new driver is built before the old one is replaced.
dkms_rebuild() {
    dkms build --force "nvidia/$DRIVER_VERSION" -k "$1" &&
        dkms install --force "nvidia/$DRIVER_VERSION" -k "$1"
}
