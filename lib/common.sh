# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# What the parts of flow-gpusched.sh share. A part is something in the kernel that
# schedules graphics cards. It has these functions, each with its name in front:
#
#   title           its name, for people
#   find            look at what this computer has
#   applies         whether this computer uses it
#   check           whether flow can be added to it here, with the reason if not
#   plan            what an installation does
#   plan_removal    what an uninstallation does
#   state           complete, partial, or none
#   restart_is_due  whether something else runs than what is installed
#   install WORK    add flow, or leave everything as it was
#   uninstall       remove flow
#   show            what is running and what is installed

readonly PARTS=(nvidia drm)
readonly ISSUES=https://github.com/galpt/flow-gpusched/issues

WORK=

say() { printf '%s\n' "$*"; }
warn() { printf '%s\n' "$*" >&2; }
die() { warn "$*"; exit 1; }

need_root() {
    [[ $EUID -eq 0 ]] || die "This needs root. Please run: sudo ./flow-gpusched.sh $1"
}

# The lock is not passed on to programs that build or install something, with 9>&-. After
# an interruption, DKMS leaves one behind that never ends, and it would keep the lock.
only_one_at_a_time() {
    exec 9>/run/flow-gpusched.lock
    flock --nonblock 9 || die "flow-gpusched.sh is already running."
}

make_work_directory() {
    WORK=$(mktemp -d /var/tmp/flow-gpusched.XXXXXX) || die "There is no room for temporary files in /var/tmp."
}

clean_up() {
    [[ -z $WORK ]] || rm -rf "${WORK:?}"
}

confirm() {
    local answer
    [[ $ASK -eq 1 ]] || return 0
    read -r -p "Continue? [y/N] " answer || return 1
    [[ $answer == [yY] || $answer == [yY][eE][sS] ]]
}

can_build_for() { [[ -e /lib/modules/$1/build/Makefile ]]; }

need_tools() {
    local tool missing=()
    for tool in "$@"; do
        command -v "$tool" >/dev/null || missing+=("$tool")
    done
    [[ ${#missing[@]} -eq 0 ]] || { warn "These programs are needed first: ${missing[*]}"; return 1; }
}

# If the kernel only loads modules with a known signature, a graphics driver that needs
# this one would not start without it.
can_load_modules() {
    local key
    [[ $(cat /sys/module/module/parameters/sig_enforce 2>/dev/null) == Y ]] ||
        grep -qE '\[(integrity|confidentiality)\]' /sys/kernel/security/lockdown 2>/dev/null || return 0
    for key in /var/lib/dkms/mok.pub /var/lib/shim-signed/mok/MOK.der; do
        [[ -f $key ]] && mokutil --test-key "$key" 2>/dev/null | grep -q 'already enrolled' && return 0
    done
    warn "Secure Boot is on, and the key that DKMS signs modules with is not enrolled. The graphics driver would not start with the new module. Please enroll the key with mokutil, or turn Secure Boot off."
    return 1
}

check_system() {
    [[ $(uname -m) == x86_64 ]] || die "Only x86-64 computers are supported."
    [[ ! -e /run/ostree-booted ]] || die "Systems with a read-only image, such as Fedora Silverblue and Bazzite, are not supported."
}

# The driver can also be in the image that the computer starts from.
refresh_initramfs() {
    local command
    if command -v limine-mkinitcpio >/dev/null; then command=(limine-mkinitcpio)
    elif command -v mkinitcpio >/dev/null; then command=(mkinitcpio -P)
    elif command -v update-initramfs >/dev/null; then command=(update-initramfs -u -k all)
    elif command -v dracut >/dev/null; then command=(dracut --force --regenerate-all)
    else
        warn "No tool was found that builds the initramfs. If yours contains the NVIDIA driver, please build it again before you restart."
        return
    fi
    say "Building the initramfs again."
    "${command[@]}" >/dev/null 9>&- || warn "${command[*]} reported a problem. Please check it before you restart."
}

# The kernels that have a module as a file, whoever built it
kernels_with_module() {
    local directory kernel file
    for directory in /lib/modules/*/; do
        kernel=$(basename "$directory")
        file=$(modinfo -k "$kernel" -n "$1" 2>/dev/null) && [[ $file == /* ]] && printf '%s\n' "$kernel"
    done
}

# The version of flow in the module of a kernel, or nothing
flow_in_module() { modinfo -k "$2" -F flow_gpusched "$1" 2>/dev/null; }
