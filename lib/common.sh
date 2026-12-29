# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# What the parts of flow-gpusched.sh share: messages, checks, and the choice of
# the backend. A backend knows one tool that builds the driver, and has these
# functions, each with the name of the tool in front:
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

BACKEND=
DRIVER_VERSION=
WORK=
FLOW_VERSION=
KERNELS=()

say() { printf '%s\n' "$*"; }
warn() { printf '%s\n' "$*" >&2; }
die() { warn "$*"; exit 1; }

backend() {
    local function=$1
    shift
    "${BACKEND}_$function" "$@"
}

find_driver() {
    local name
    for name in "${BACKENDS[@]}"; do
        if "${name}_present"; then
            BACKEND=$name
            DRIVER_VERSION=$(backend version)
            break
        fi
    done
    [[ -n $DRIVER_VERSION ]] || DRIVER_VERSION=$(other_driver_version)
    FLOW_VERSION=$(flow_version_of "$(patch_file)")
}

# A driver can also come ready-built, or from a package with a name of its own, as
# on Debian.
other_driver_version() {
    modinfo -F version nvidia 2>/dev/null ||
        dkms status 2>/dev/null | sed -nE 's#^nvidia[a-z-]*/([0-9.]+).*#\1#p' | sort -V | tail -n 1
}

patch_file() {
    [[ -n $DRIVER_VERSION && -f $PATCHES/$DRIVER_VERSION.patch ]] && printf '%s' "$PATCHES/$DRIVER_VERSION.patch"
}

supported_versions() {
    local file
    for file in "$PATCHES"/*.patch; do
        basename "$file" .patch
    done | paste -sd ' '
}

flow_version_of() {
    [[ -n $1 ]] && sed -n 's/^+#define NV_FLOW_VERSION "\(.*\)"$/\1/p' "$1" | head -n 1
}

need_root() {
    [[ $EUID -eq 0 ]] || die "This needs root. Please run: sudo ./flow-gpusched.sh $1"
}

only_one_at_a_time() {
    exec 9>/run/flow-gpusched.lock
    flock -n 9 || die "flow-gpusched.sh is already running."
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

check_system() {
    [[ $(uname -m) == x86_64 ]] || die "Only x86-64 computers are supported."
    [[ ! -e /run/ostree-booted ]] || die "Systems with a read-only image, such as Fedora Silverblue and Bazzite, are not supported."
}

check_driver() {
    [[ -n $DRIVER_VERSION ]] || die "No NVIDIA driver was found. Please install it first. $(package_advice)"
    [[ -n $(patch_file) ]] ||
        die "The NVIDIA driver $DRIVER_VERSION is not supported yet, only $(supported_versions). Please open an issue to ask for it: https://github.com/galpt/flow-gpusched/issues"
    [[ -n $BACKEND ]] || die "Flow cannot be added to the package that this NVIDIA driver came from. $(package_advice)"
    backend is_open || die "This is NVIDIA's closed driver. Flow needs the open one. $(package_advice)"
    [[ ${#KERNELS[@]} -gt 0 ]] || die "The driver was not built for any kernel yet. Please install the headers of your kernel first."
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
    "${command[@]}" >/dev/null || warn "${command[*]} reported a problem. Please check it before you restart."
}

remove_store() { rm -rf "${STORE:?}"; }
