# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Distributions that use pacman also have the driver ready-built, in a package for each
# kernel, such as linux-cachyos-nvidia-open. Flow cannot be added to those. This replaces
# them with the package that builds the same version of the driver on this computer, and
# puts them back when flow is removed.

readonly READY_SOURCE=nvidia-open-dkms
readonly READY_NOTES=/var/lib/flow-gpusched
readonly READY_NOTE=$READY_NOTES/replaced-packages

# pacman answers its question about conflicting packages with no if nobody is asked.
# The 4 stands for that question, and turns the answer into yes.
readonly READY_REPLACE=(--noconfirm --ask 4)

# A kernel and the package that its driver came from in each entry
READY_DRIVERS=()

ready_find() {
    local kernel package
    READY_DRIVERS=()
    command -v pacman >/dev/null || return 0
    while read -r kernel; do
        package=$(ready_owner "$kernel") && READY_DRIVERS+=("$kernel $package")
    done < <(kernels_with_module nvidia)
}

ready_present() { [[ ${#READY_DRIVERS[@]} -gt 0 ]]; }

ready_was_replaced() { [[ -e $READY_NOTE ]]; }

# The kernels that lost their ready-built driver and have no other one, such as after an
# interruption
ready_kernels_without_driver() {
    local directory kernel
    ready_was_replaced || return 0
    for directory in /lib/modules/*/; do
        kernel=$(basename "$directory")
        grep -q "^$(ready_kernel_package "$kernel") " "$READY_NOTE" || continue
        modinfo -k "$kernel" nvidia >/dev/null 2>&1 || printf '%s\n' "$kernel"
    done
}

ready_advise_to_put_back() {
    printf 'Linux %s has no NVIDIA driver. Run uninstall to put the ready-built driver back. After that, install can be tried again.' "$(ready_kernels_without_driver | paste -sd ' ')"
}

ready_packages() { printf '%s\n' "${READY_DRIVERS[@]#* }" | sort -u; }

ready_owner() { pacman -Qqo "$(modinfo -k "$1" -n nvidia 2>/dev/null)" 2>/dev/null; }

ready_kernel_package() { cat "/lib/modules/$1/pkgbase" 2>/dev/null; }

ready_installed_version() { LC_ALL=C pacman -Q "$1" 2>/dev/null | cut -d ' ' -f 2; }

# The version in the package lists, which are as old as the last update of the computer
ready_offered_version() { LC_ALL=C pacman -Spdd --print-format '%n %v' "$1" 2>/dev/null | sed -n "s/^$1 //p"; }

ready_advise_update() {
    warn "The version of $1 that pacman offers does not fit this computer. Please update the computer with 'sudo pacman -Syu', restart it, and try again."
}

# Everything that could go wrong is checked before the first change.
ready_check() {
    local entry kernel package base version
    for entry in "${READY_DRIVERS[@]}"; do
        kernel=${entry%% *} package=${entry#* }
        [[ $(modinfo -k "$kernel" -F license nvidia) == *GPL* ]] ||
            { warn "$package has NVIDIA's closed driver. Flow needs the open one, which older graphics cards do not work with, so the script does not replace it."; return 1; }
        base=$(ready_kernel_package "$kernel")
        version=$(ready_installed_version "${base:-none}")
        [[ -n $version ]] || { warn "The package of Linux $kernel was not found, so its driver cannot be replaced."; return 1; }
        [[ $(ready_offered_version "$base-headers") == "$version" ]] || { ready_advise_update "$base-headers"; return 1; }
        # The way back needs the same package again.
        [[ $(ready_offered_version "$package") == "$(ready_installed_version "$package")" ]] || { ready_advise_update "$package"; return 1; }
    done
    version=$(ready_offered_version "$READY_SOURCE")
    [[ ${version%-*} == "$DRIVER_VERSION" ]] || { ready_advise_update "$READY_SOURCE"; return 1; }
    can_load_modules
}

ready_plan() {
    say "This replaces the ready-built NVIDIA driver ($(ready_packages | paste -sd ' ')) with $READY_SOURCE, which builds the same version on this computer. The headers of the kernels are installed as well. Uninstalling flow puts the ready-built driver back."
}

# The lock of this script must not stay with a program that pacman leaves running.
ready_pacman() { pacman -S "$@" </dev/null >"$WORK/pacman.log" 2>&1 9>&-; }

ready_show_log() { tail -n 20 "$WORK/pacman.log" >&2; }

ready_replace() {
    local entry kernel packages headers=()
    mapfile -t packages < <(ready_packages)
    mkdir -p "$READY_NOTES" || return 1
    for entry in "${READY_DRIVERS[@]}"; do
        kernel=${entry%% *}
        headers+=("$(ready_kernel_package "$kernel")-headers")
        printf '%s %s\n' "$(ready_kernel_package "$kernel")" "${entry#* }"
    done >"$READY_NOTE"

    say "Replacing the ready-built NVIDIA driver with $READY_SOURCE. This can take a few minutes."
    if ! ready_pacman --noconfirm --downloadonly "${packages[@]}" ||
        ! ready_pacman "${READY_REPLACE[@]}" --needed "$READY_SOURCE" "${headers[@]}"; then
        ready_show_log
        warn "The packages could not be replaced."
        ready_find
        # pacman changes nothing if it stops before the packages are replaced.
        if ready_present; then ready_forget; else ready_put_back; fi
        return 1
    fi

    for entry in "${READY_DRIVERS[@]}"; do
        kernel=${entry%% *}
        if [[ $(modinfo -k "$kernel" -F version nvidia 2>/dev/null) != "$DRIVER_VERSION" ]]; then
            ready_show_log
            warn "$READY_SOURCE could not be built for Linux $kernel."
            ready_put_back
            return 1
        fi
    done
}

# The packages for the kernels that are there now. It fails if one of them would be left
# without a driver, such as a kernel that was installed after the packages were replaced.
ready_packages_to_put_back() {
    local directory kernel base package
    for directory in /lib/modules/*/; do
        kernel=$(basename "$directory")
        base=$(ready_kernel_package "$kernel")
        package=$(sed -n "s/^${base:-none} //p" "$READY_NOTE")
        if [[ -n $package ]]; then
            [[ $(ready_offered_version "$base") == "$(ready_installed_version "$base")" ]] || return 1
            printf '%s\n' "$package"
        elif modinfo -k "$kernel" nvidia >/dev/null 2>&1; then return 1; fi
    done
}

ready_put_back() {
    local packages kernel complete=1
    say "Putting the ready-built NVIDIA driver back."
    if packages=$(ready_packages_to_put_back | sort -u; exit "${PIPESTATUS[0]}") && [[ -n $packages ]]; then
        mapfile -t packages <<<"$packages"
        if ready_pacman "${READY_REPLACE[@]}" "${packages[@]}"; then
            while read -r kernel; do
                ready_owner "$kernel" >/dev/null || complete=0
            done < <(kernels_with_module nvidia)
            if [[ $complete -eq 1 ]]; then
                say "DKMS and the headers of the kernels stay installed, as other drivers can need them."
                ready_forget
                return 0
            fi
        fi
        ready_show_log
    fi
    ready_forget
    warn "The ready-built driver could not be put back, as pacman does not offer it for all kernels that are installed. $READY_SOURCE stays in its place, without flow."
    return 1
}

ready_forget() { rm -rf "${READY_NOTES:?}"; }
