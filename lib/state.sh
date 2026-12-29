# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Finds out whether flow is there. The driver itself says so in two places: in the
# module files, for the next start, and in /proc while it runs. Neither depends on
# files that an installation left behind.

readonly RUNNING_FLOW=/proc/driver/nvidia/flow
readonly RUNNING_DRIVER=/sys/module/nvidia/version

module_kernels() {
    local directory kernel
    for directory in /lib/modules/*/; do
        kernel=$(basename "$directory")
        modinfo -k "$kernel" -n nvidia >/dev/null 2>&1 && printf '%s\n' "$kernel"
    done
}

flow_in_kernel() { modinfo -k "$1" -F flow_gpusched nvidia 2>/dev/null; }

kernels_with_flow() {
    local kernel
    while read -r kernel; do
        [[ -z $(flow_in_kernel "$kernel") ]] || printf '%s\n' "$kernel"
    done < <(module_kernels)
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
    if [[ -n $BACKEND ]]; then backend kernels; else module_kernels; fi
}

# complete: all of these kernels have this version of flow in their driver
# partial:  something is there, but not all of it, or not this version
# none:     nothing is there
installed_state() {
    local kernel total=0 current=0 any=0 set_up=0
    while read -r kernel; do
        total=$((total + 1))
        case $(flow_in_kernel "$kernel") in
        '') ;;
        "$FLOW_VERSION") current=$((current + 1)); any=1 ;;
        *) any=1 ;;
        esac
    done < <(kernels_to_cover)
    [[ -n $BACKEND ]] && backend is_set_up && set_up=1

    if [[ $set_up -eq 1 && $total -gt 0 && $current -eq $total ]]; then echo complete
    elif [[ $set_up -eq 1 || $any -eq 1 || -n $(old_configurations) ]]; then echo partial
    else echo none; fi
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
    else
        say "Installed driver:  $DRIVER_VERSION, from a package that flow cannot be added to"
    fi
    while read -r kernel; do
        version=$(flow_in_kernel "$kernel")
        say "  Linux $kernel: ${version:+with flow }${version:-without flow}"
    done < <(module_kernels)
}

show_verdict() {
    local running
    running=$(running_flow)
    case $(installed_state) in
    complete)
        if [[ -n $running ]]; then say "Flow is installed and running."
        else say "Flow is installed. It starts with the next restart of the computer."; fi ;;
    partial)
        if [[ -z $(kernels_with_flow) ]]; then
            say "Flow was installed, but the driver does not contain it, because it was updated since or the installation was interrupted."
        elif [[ -n $BACKEND ]] && ! backend is_set_up; then
            say "The driver contains flow, but its package has been installed again since, so the next build would leave flow out."
        else
            say "Flow is only installed in part, or in another version."
        fi
        if [[ -n $(patch_file) ]]; then say "Run install to complete it, or uninstall to remove it."
        else say "The driver $DRIVER_VERSION is not supported yet, only $(supported_versions). Run uninstall to remove what is left."; fi ;;
    none)
        if [[ -n $running ]]; then say "Flow is not installed any more. It still runs until the next restart of the computer."
        else say "Flow is not installed."; fi ;;
    esac
}

show_status() {
    say ""
    show_running
    show_installed
    say ""
    show_verdict
}

state_exit_code() {
    case $(installed_state) in
    complete) return 0 ;;
    none) return 3 ;;
    *) return 4 ;;
    esac
}
