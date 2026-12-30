#!/bin/bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Adds flow to what schedules the graphics cards of this computer, removes it, or shows
# whether it is there.

set -uo pipefail

HERE=$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")
readonly HERE
# shellcheck source=lib/common.sh
source "$HERE/lib/common.sh"
# shellcheck source=lib/nvidia.sh
source "$HERE/lib/nvidia.sh"
# shellcheck source=lib/drm.sh
source "$HERE/lib/drm.sh"

usage() {
    cat <<END
Usage: ./flow-gpusched.sh status [PART]
       sudo ./flow-gpusched.sh install [PART] [--yes]
       sudo ./flow-gpusched.sh uninstall [PART] [--yes]

status      Show whether flow is installed and running.
install     Add flow.
uninstall   Go back to the original.
--yes       Do not ask before changing something.

PART is one of these. Without it, everything that this computer uses is meant.

nvidia      The NVIDIA driver.
drm         The GPU scheduler of Linux, which amdgpu and other drivers use.

status exits with 0 if flow is installed, 3 if it is not, and 4 if it is only
installed in part or in another version.
END
}

# The parts that were asked for, or that this computer uses
choose_parts() {
    local part
    for part in "${PARTS[@]}"; do
        "${part}_find"
        if [[ -n $ASKED_FOR ]]; then [[ $part == "$ASKED_FOR" ]] && CHOSEN+=("$part")
        elif "${part}_applies"; then CHOSEN+=("$part"); fi
    done
    [[ ${#CHOSEN[@]} -gt 0 ]]
}

show_status() {
    local part
    for part in "${CHOSEN[@]}"; do
        say ""
        say "== $("${part}_title") =="
        "${part}_show"
    done
}

# A part that flow cannot be added to here does not count as missing.
state_exit_code() {
    local part complete=0 none=0
    for part in "${CHOSEN[@]}"; do
        case $("${part}_state") in
        complete) complete=1 ;;
        none) ! "${part}_check" >/dev/null 2>&1 || none=1 ;;
        *) return 4 ;;
        esac
    done
    [[ $complete -eq 1 ]] || return 3
    [[ $none -eq 0 ]] || return 4
}

# Runs a step for each of the parts, and goes on if one fails.
change_parts() {
    local step=$1 part failed=0
    shift
    confirm || { say "Nothing was changed."; return 1; }
    clean_up
    make_work_directory
    trap 'warn "Interrupted. Run install to finish an installation, or uninstall to go back."; exit 130' INT TERM
    for part in "$@"; do
        mkdir "$WORK/$part" && "${part}_$step" "$WORK/$part" || failed=1
    done
    refresh_initramfs
    show_status
    return "$failed"
}

install_flow() {
    local part reason present=0 wanted=() refused=() reasons=()
    check_system
    for part in "${CHOSEN[@]}"; do
        if [[ $("${part}_state") == complete ]]; then
            say "Flow is already in the $("${part}_title")."
            present=1
        elif reason=$("${part}_check" 2>&1); then wanted+=("$part")
        else
            refused+=("$part")
            reasons+=("$reason")
        fi
    done
    if [[ ${#wanted[@]} -eq 0 ]]; then
        [[ ${#refused[@]} -eq 0 ]] || warn "$(printf '%s\n' "${reasons[@]}")"
        [[ ${#refused[@]} -eq 0 || $present -eq 1 ]] || die "Nothing was changed."
        show_status
        say "There is nothing to install."
        return 0
    fi

    for part in "${wanted[@]}"; do "${part}_plan"; done
    change_parts install "${wanted[@]}" || return 1
    [[ ${#refused[@]} -eq 0 ]] || install_refused "${refused[@]}"
}

# One part can bring what another one was missing, such as the headers of a kernel.
install_refused() {
    local part failed=0
    for part in "$@"; do
        "${part}_find"
        say ""
        if "${part}_check"; then
            "${part}_plan"
            change_parts install "$part" || failed=1
        fi
    done
    return "$failed"
}

uninstall_flow() {
    local part wanted=()
    for part in "${CHOSEN[@]}"; do
        [[ $("${part}_state") == none ]] || wanted+=("$part")
    done
    if [[ ${#wanted[@]} -eq 0 ]]; then
        show_status
        say "There is nothing to uninstall."
        return 0
    fi

    for part in "${wanted[@]}"; do "${part}_plan_removal"; done
    change_parts uninstall "${wanted[@]}"
}

advise_restart() {
    local part
    for part in "${CHOSEN[@]}"; do
        "${part}_restart_is_due" || continue
        say ""
        say "Please save your work and restart the computer to finish."
        return
    done
}

main() {
    local action=${1:-} argument
    [[ $# -gt 0 ]] && shift
    ASK=1
    ASKED_FOR=
    CHOSEN=()
    for argument in "$@"; do
        case $argument in
        --yes) ASK=0 ;;
        nvidia | drm) ASKED_FOR=$argument ;;
        *) usage >&2; exit 2 ;;
        esac
    done

    case $action in
    status)
        choose_parts || { say "This computer uses nothing that flow can be added to."; exit 3; }
        show_status
        state_exit_code ;;
    install | uninstall)
        need_root "$action"
        only_one_at_a_time
        trap clean_up EXIT
        choose_parts || die "This computer uses nothing that flow can be added to."
        "${action}_flow" || exit 1
        advise_restart ;;
    help | -h | --help)
        usage ;;
    *)
        usage >&2
        exit 2 ;;
    esac
}

main "$@"
