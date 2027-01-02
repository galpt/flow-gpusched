# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# The part for the NVIDIA driver. Tools of the distribution build it, and there is a
# backend for each, which has these functions, each with the name of the tool in
# front:
#
#   present         whether this tool builds the driver here
#   version         the version of the driver
#   describe        the name of the tool, for people
#   is_open         whether it builds the open driver
#   is_set_up       whether the tool will build flow into the driver
#   kernels         the kernels that it built the driver for, and still can
#   prepare WORK    get everything ready in a directory, without a change elsewhere
#   set_up WORK     make the tool build flow into the driver
#   remove          make the tool build the original driver
#   rebuild KERNEL  build and install the driver for a kernel

readonly BACKENDS=(dkms akmods)
readonly STORE=/usr/src/flow-gpusched
readonly PATCHES=$HERE/patches/nvidia
readonly RUNNING_FLOW=/proc/driver/nvidia/flow
readonly RUNNING_DRIVER=/sys/module/nvidia/version

# shellcheck source=lib/nvidia/source.sh
source "$HERE/lib/nvidia/source.sh"
# shellcheck source=lib/nvidia/dkms.sh
source "$HERE/lib/nvidia/dkms.sh"
# shellcheck source=lib/nvidia/akmods.sh
source "$HERE/lib/nvidia/akmods.sh"
# shellcheck source=lib/nvidia/ready_built.sh
source "$HERE/lib/nvidia/ready_built.sh"
# shellcheck source=lib/nvidia/vram.sh
source "$HERE/lib/nvidia/vram.sh"

BACKEND=
DRIVER_VERSION=
FLOW_VERSION=
KERNELS=()

nvidia_title() { printf 'NVIDIA driver'; }

backend() {
    local function=$1
    shift
    "${BACKEND}_$function" "$@"
}

nvidia_find() {
    local name
    BACKEND= DRIVER_VERSION= KERNELS=()
    for name in "${BACKENDS[@]}"; do
        if "${name}_present"; then
            BACKEND=$name
            DRIVER_VERSION=$(backend version)
            break
        fi
    done
    [[ -n $DRIVER_VERSION ]] || DRIVER_VERSION=$(other_driver_version)
    FLOW_VERSION=$(flow_version_of "$(patch_file)")
    if [[ -n $BACKEND ]]; then mapfile -t KERNELS < <(backend kernels); else ready_find; fi
}

nvidia_applies() { [[ -n $DRIVER_VERSION || -n $(old_configurations) ]] || vram_is_left; }

# A driver can also come ready-built, or from a package with a name of its own, as
# on Debian. The files of the running kernel are gone if it was updated since the start.
other_driver_version() {
    modinfo -F version nvidia 2>/dev/null ||
        modinfo -k "$(kernels_with_module nvidia | sort -V | tail -n 1)" -F version nvidia 2>/dev/null ||
        dkms status 2>/dev/null | sed -nE 's#^nvidia[a-z-]*/([0-9.]+).*#\1#p' | sort -V | tail -n 1
}

patch_file() {
    [[ -n $DRIVER_VERSION && -f $PATCHES/$DRIVER_VERSION.patch ]] && printf '%s' "$PATCHES/$DRIVER_VERSION.patch"
}

# Fixes for errors of the driver itself, which NVIDIA has not released yet, in order
fixes_files() { compgen -G "$PATCHES/fixes/$DRIVER_VERSION/*.patch" | sort; }

supported_versions() {
    local file
    for file in "$PATCHES"/*.patch; do
        basename "$file" .patch
    done | paste -sd ' '
}

flow_version_of() {
    [[ -n $1 ]] && sed -n 's/^+#define NV_FLOW_VERSION "\(.*\)"$/\1/p' "$1" | head -n 1
}

nvidia_check() {
    [[ -n $DRIVER_VERSION ]] || { warn "No NVIDIA driver was found. Please install it first. $(package_advice)"; return 1; }
    [[ -n $(patch_file) ]] ||
        { warn "The NVIDIA driver $DRIVER_VERSION is not supported yet, only $(supported_versions). Please open an issue to ask for it: $ISSUES"; return 1; }
    if [[ -z $BACKEND ]] && ready_present; then
        ready_check
        return
    fi
    [[ -z $(ready_kernels_without_driver) ]] || { warn "$(ready_advise_to_put_back)"; return 1; }
    [[ -n $BACKEND ]] || { warn "Flow cannot be added to the package that this NVIDIA driver came from. $(package_advice)"; return 1; }
    backend is_open || { warn "This is NVIDIA's closed driver. Flow needs the open one. $(package_advice)"; return 1; }
    [[ ${#KERNELS[@]} -gt 0 ]] || { warn "The driver was not built for any kernel yet. Please install the headers of your kernel first."; return 1; }
}

# Which package has a driver that flow can be added to
package_advice() {
    local ID='' ID_LIKE=''
    # shellcheck source=/dev/null
    [[ -r /etc/os-release ]] && source /etc/os-release
    case " $ID $ID_LIKE " in
    *" arch "*) printf 'The package to use is nvidia-open-dkms.' ;;
    *" fedora "*) printf 'The package to use is akmod-nvidia from RPM Fusion.' ;;
    *" ubuntu "*) printf 'The package to use is nvidia-dkms-%s-open.' "${DRIVER_VERSION%%.*}" ;;
    *) printf 'The package to use is one that builds the open driver with DKMS.' ;;
    esac
}

remove_store() { rm -rf "${STORE:?}"; }

# Fails if there was no ready-built driver before, or if it cannot be put back.
put_ready_built_back() {
    ready_was_replaced && ready_put_back || return 1
    remove_store
    nvidia_find
}

nvidia_plan() {
    [[ -n $BACKEND ]] || ready_plan
    [[ $(driver_state) == complete ]] || say "This builds the NVIDIA driver $DRIVER_VERSION again, with flow $FLOW_VERSION."
    say "This installs a Vulkan layer that keeps what games use in the video memory."
}

nvidia_plan_removal() {
    say "This removes flow from the $(nvidia_title)."
    ! ready_was_replaced || say "It also puts the ready-built driver back that flow replaced."
}

# Builds the driver for the kernels that had it at the start, with or without flow.
rebuild_all() {
    local kernel failed=0
    for kernel in "${KERNELS[@]}"; do
        say "Building the driver for Linux $kernel. This can take a few minutes."
        if ! backend rebuild "$kernel" </dev/null >"$WORK/rebuild.log" 2>&1 9>&-; then
            tail -n 20 "$WORK/rebuild.log" >&2
            warn "The driver could not be built for Linux $kernel."
            failed=1
        fi
    done
    return "$failed"
}

nvidia_take_back() {
    warn "Going back to the NVIDIA driver without flow."
    backend remove
    vram_remove
    if put_ready_built_back; then :
    elif rebuild_all; then
        remove_store
        warn "The NVIDIA driver is the original one again."
    else
        warn "The original driver could not be built either. Please reinstall the NVIDIA driver package before you restart."
    fi
    return 1
}

nvidia_install() {
    local replaced=0
    if [[ $(driver_state) == complete ]]; then
        vram_build "$1" && vram_install "$1"
        return
    fi
    if [[ -z $BACKEND ]]; then
        ready_replace || return 1
        nvidia_find
        replaced=1
    fi
    if ! { vram_build "$1" && backend prepare "$1"; }; then
        [[ $replaced -eq 0 ]] || put_ready_built_back
        return 1
    fi
    if backend set_up "$1" && rebuild_all && vram_install "$1" && [[ $(nvidia_state) == complete ]]; then
        return 0
    fi
    nvidia_take_back
}

nvidia_uninstall() {
    [[ -n $BACKEND ]] && backend remove
    remove_configuration
    vram_remove
    ! put_ready_built_back || return 0
    if [[ -n $(kernels_with_flow) ]]; then
        [[ -n $BACKEND ]] || { warn "The package that builds the driver is gone. Please reinstall the NVIDIA driver package."; return 1; }
        rebuild_all || { warn "The original driver could not be built. Please reinstall the NVIDIA driver package before you restart."; return 1; }
    fi
    remove_store
}

# Whether flow is there is answered by the driver itself: in the module files, for
# the next start, and in /proc while it runs. Neither depends on files that an
# installation left behind.

kernels_with_flow() {
    local kernel
    while read -r kernel; do
        [[ -z $(flow_in_module nvidia "$kernel") ]] || printf '%s\n' "$kernel"
    done < <(kernels_with_module nvidia)
}

old_configurations() { grep -lF "$DKMS_MARK" /etc/dkms/nvidia-*.conf 2>/dev/null; }

# Also those for a driver that has since been updated
remove_configuration() {
    local file
    while read -r file; do
        rm -f "$file"
    done < <(old_configurations)
}

# The kernels that flow should be in, which leaves out those that another package
# brings a ready-built driver for.
kernels_to_cover() {
    if [[ -n $BACKEND ]]; then backend kernels; else kernels_with_module nvidia; fi
}

running_flow() { sed -n 's/^flow-gpusched \(.*\): \(.*\)$/\1 \2/p' "$RUNNING_FLOW" 2>/dev/null; }

show_running() {
    local version state
    if [[ ! -e $RUNNING_DRIVER ]]; then
        say "Running driver:    none"
        return
    fi
    read -r version state < <(running_flow)
    if [[ -n ${version:-} ]]; then
        say "Running driver:    $(<"$RUNNING_DRIVER"), with flow $version, turned $state"
    else
        say "Running driver:    $(<"$RUNNING_DRIVER"), without flow"
    fi
}

show_installed() {
    local kernel version
    if [[ -z $DRIVER_VERSION ]]; then
        say "Installed driver:  none"
        return
    fi
    if [[ -n $BACKEND ]]; then
        say "Installed driver:  $DRIVER_VERSION, built by $(backend describe)"
    elif ready_present; then
        say "Installed driver:  $DRIVER_VERSION, ready-built, from $(ready_packages | paste -sd ' ')"
    else
        say "Installed driver:  $DRIVER_VERSION, from a package that flow cannot be added to"
    fi
    while read -r kernel; do
        version=$(flow_in_module nvidia "$kernel")
        say "  Linux $kernel: ${version:+with flow }${version:-without flow}"
    done < <(kernels_with_module nvidia)
}

nvidia_restart_is_due() {
    local running
    running=$(running_flow)
    case $(nvidia_state) in
    complete) [[ ${running%% *} != "$FLOW_VERSION" ]] ;;
    none) [[ -n $running ]] ;;
    *) return 1 ;;
    esac
}

show_verdict() {
    case $(nvidia_state) in
    complete)
        if nvidia_restart_is_due; then say "Flow $FLOW_VERSION is installed. It starts with the next restart of the computer."
        else say "Flow is installed and running."; fi ;;
    partial)
        if [[ -n $(ready_kernels_without_driver) ]]; then
            say "$(ready_advise_to_put_back)"
            return
        fi
        if [[ -z $(kernels_with_flow) ]]; then
            say "Flow was installed, but the driver does not contain it, because it was updated since or the installation was interrupted."
        elif [[ $(driver_state) == complete ]]; then
            say "The driver contains flow, but the layer for the video memory is missing, or from another version."
        elif [[ -n $BACKEND ]] && ! backend is_set_up; then
            say "The driver contains flow, but its package has been installed again since, so the next build would leave flow out."
        else
            say "Flow is only installed in part, or in another version."
        fi
        if [[ -n $(patch_file) ]]; then say "Run install to complete it, or uninstall to remove it."
        else say "The driver $DRIVER_VERSION is not supported yet, only $(supported_versions). Run uninstall to remove what is left."; fi ;;
    none)
        if nvidia_restart_is_due; then say "Flow is not installed any more. It still runs until the next restart of the computer."
        else say "Flow is not installed."; fi ;;
    esac
}

# complete: all of these kernels have this version of flow in their driver, and the layer
#           for the video memory is there
# partial:  something is there, but not all of it, or not this version
# none:     nothing is there
nvidia_state() {
    local state
    state=$(driver_state)
    case $state in
    complete) if vram_is_current; then echo complete; else echo partial; fi ;;
    none) if vram_is_left; then echo partial; else echo none; fi ;;
    *) echo "$state" ;;
    esac
}

# The same for the driver alone
driver_state() {
    local kernel total=0 current=0 any=0 set_up=0
    while read -r kernel; do
        total=$((total + 1))
        case $(flow_in_module nvidia "$kernel") in
        '') ;;
        "$FLOW_VERSION") current=$((current + 1)); any=1 ;;
        *) any=1 ;;
        esac
    done < <(kernels_to_cover)
    [[ -n $BACKEND ]] && backend is_set_up && set_up=1

    if [[ $set_up -eq 1 && $total -gt 0 && $current -eq $total && -z $(ready_kernels_without_driver) ]]; then echo complete
    elif [[ $set_up -eq 1 || $any -eq 1 || -n $(old_configurations) || -e $STORE ]] || ready_was_replaced; then echo partial
    else echo none; fi
}

nvidia_show() {
    show_running
    show_installed
    vram_show
    show_verdict
}
