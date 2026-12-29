#!/bin/bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Adds flow to the NVIDIA driver that the distribution installed, removes it, or
# shows whether it is there.

set -uo pipefail

HERE=$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")
readonly HERE
# shellcheck source=lib/common.sh
source "$HERE/lib/common.sh"
# shellcheck source=lib/source.sh
source "$HERE/lib/source.sh"
# shellcheck source=lib/dkms.sh
source "$HERE/lib/dkms.sh"
# shellcheck source=lib/akmods.sh
source "$HERE/lib/akmods.sh"
# shellcheck source=lib/state.sh
source "$HERE/lib/state.sh"

usage() {
    cat <<END
Usage: ./flow-gpusched.sh status
       sudo ./flow-gpusched.sh install [--yes]
       sudo ./flow-gpusched.sh uninstall [--yes]

status      Show whether flow is installed and running.
install     Add flow to the NVIDIA driver, and build the driver again.
uninstall   Build the driver again without flow.
--yes       Do not ask before changing something.

status exits with 0 if flow is installed, 3 if it is not, and 4 if it is only
installed in part or for another version of the driver.
END
}

# Builds the driver for the kernels that had it at the start, with or without flow.
rebuild_all() {
    local kernel failed=0
    for kernel in "${KERNELS[@]}"; do
        say "Building the driver for Linux $kernel. This can take a few minutes."
        if ! backend rebuild "$kernel" </dev/null >"$WORK/rebuild.log" 2>&1; then
            tail -n 20 "$WORK/rebuild.log" >&2
            warn "The driver could not be built for Linux $kernel."
            failed=1
        fi
    done
    return "$failed"
}

take_back() {
    warn "Going back to the driver without flow."
    backend remove
    rebuild_all || die "The original driver could not be built either. Please reinstall the NVIDIA driver package before you restart."
    remove_store
    refresh_initramfs
    die "Flow was not installed. The driver is the original one again."
}

install_flow() {
    check_system
    check_driver
    if [[ $(installed_state) == complete ]]; then
        show_status
        say "There is nothing to install."
        return 0
    fi

    say "This builds the NVIDIA driver $DRIVER_VERSION again, with flow $FLOW_VERSION."
    confirm || { say "Nothing was changed."; return 1; }

    make_work_directory
    backend prepare "$WORK" || die "Nothing was changed."
    trap 'warn "Interrupted. Run install again to finish, or uninstall to go back."; exit 130' INT TERM
    backend set_up "$WORK" || take_back
    rebuild_all || take_back
    [[ $(installed_state) == complete ]] || take_back
    refresh_initramfs
    show_status
}

uninstall_flow() {
    if [[ $(installed_state) == none ]]; then
        remove_store
        show_status
        say "There is nothing to uninstall."
        return 0
    fi

    say "This removes flow, and builds the original NVIDIA driver again."
    confirm || { say "Nothing was changed."; return 1; }

    make_work_directory
    trap 'warn "Interrupted. Run uninstall again to finish."; exit 130' INT TERM
    [[ -n $BACKEND ]] && backend remove
    remove_configuration
    if [[ -n $(kernels_with_flow) ]]; then
        [[ -n $BACKEND ]] || die "The package that builds the driver is gone. Please reinstall the NVIDIA driver package."
        rebuild_all || die "The original driver could not be built. Please reinstall the NVIDIA driver package before you restart."
    fi
    remove_store
    refresh_initramfs
    show_status
}

main() {
    local action=${1:-} option
    [[ $# -gt 0 ]] && shift
    ASK=1
    for option in "$@"; do
        [[ $option == --yes ]] || { usage >&2; exit 2; }
        ASK=0
    done

    case $action in
    status)
        find_driver
        show_status
        state_exit_code ;;
    install | uninstall)
        need_root "$action"
        only_one_at_a_time
        trap clean_up EXIT
        find_driver
        [[ -z $BACKEND ]] || mapfile -t KERNELS < <(backend kernels)
        "${action}_flow" ;;
    help | -h | --help)
        usage ;;
    *)
        usage >&2
        exit 2 ;;
    esac
}

main "$@"
