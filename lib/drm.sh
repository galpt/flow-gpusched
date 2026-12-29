# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# The part for the GPU scheduler of Linux, which amdgpu and other drivers share. It is
# a module of its own, gpu-sched. DKMS builds it with flow in place of the original one,
# which it keeps and puts back once this one is removed.

readonly DRM_PACKAGE=flow-gpu-sched
readonly DRM_TREE=/usr/src/$DRM_PACKAGE
readonly DRM_STATE=/var/lib/dkms/$DRM_PACKAGE
readonly DRM_PATCHES=$HERE/patches/linux
readonly DRM_RUNNING=/sys/module/gpu_sched
readonly DRM_POLICY_FLOW=3

DRM_VERSION=
DRM_SERIES=
DRM_KERNELS=()

drm_title() { printf 'GPU scheduler of Linux'; }

drm_find() {
    local file
    for file in "$DRM_PATCHES"/*.patch; do
        DRM_SERIES+="${DRM_SERIES:+ }$(basename "$file" .patch)"
        DRM_VERSION=$(sed -n 's/^+#define DRM_SCHED_FLOW_VERSION "\(.*\)"$/\1/p' "$file")
    done
    mapfile -t DRM_KERNELS < <(drm_kernels)
}

# A regular expression for the names of the supported kernels
drm_pattern() {
    local series=${DRM_SERIES//./\\.}
    printf '^(%s)[.-]' "${series// /|}"
}

drm_is_supported() { [[ $1 =~ $(drm_pattern) ]]; }

drm_kernels() {
    local kernel
    while read -r kernel; do
        drm_is_supported "$kernel" && can_build_for "$kernel" && printf '%s\n' "$kernel"
    done < <(kernels_with_module gpu_sched)
}

# The drivers that use the scheduler now
drm_users() {
    local user users=()
    for user in "$DRM_RUNNING"/holders/*; do
        [[ -e $user ]] && users+=("$(basename "$user")")
    done
    printf '%s' "${users[*]}"
}

drm_applies() { [[ -n $(drm_users) || $(drm_state) != none ]]; }

drm_check() {
    if [[ ${#DRM_KERNELS[@]} -eq 0 ]]; then
        warn "Flow supports the GPU scheduler of Linux ${DRM_SERIES// / and }. No such kernel is installed along with its headers. Please open an issue to ask for another one: $ISSUES"
        return 1
    fi
    need_tools dkms patch make || return 1
    drm_can_load
}

# If the kernel only loads modules with a known signature, a graphics driver that needs
# this one would not start without it.
drm_can_load() {
    local key
    [[ $(cat /sys/module/module/parameters/sig_enforce 2>/dev/null) == Y ]] ||
        grep -qE '\[(integrity|confidentiality)\]' /sys/kernel/security/lockdown 2>/dev/null || return 0
    for key in /var/lib/dkms/mok.pub /var/lib/shim-signed/mok/MOK.der; do
        [[ -f $key ]] && mokutil --test-key "$key" 2>/dev/null | grep -q 'already enrolled' && return 0
    done
    warn "Secure Boot is on, and the key that DKMS signs modules with is not enrolled. The graphics driver would not start with the new module. Please enroll the key with mokutil, or turn Secure Boot off."
    return 1
}

drm_plan() { say "This builds the GPU scheduler of Linux (gpu-sched) with flow $DRM_VERSION, for ${DRM_KERNELS[*]}."; }

# The hooks of some distributions tell the name from the version by the last dash.
drm_package_version() { printf '%s' "${DRM_VERSION//-/.}"; }

drm_versions() {
    {
        dkms status "$DRM_PACKAGE" 2>/dev/null | sed -nE "s#^$DRM_PACKAGE[/,] ?([^,: ]+).*#\1#p"
        compgen -G "$DRM_TREE-*" | sed "s#^$DRM_TREE-##"
    } | sort -u
}

# Writes the source package with the patches applied.
drm_write_package() {
    local package=$1 series
    mkdir -p "$package" && cp "$HERE/dkms/Makefile" "$package/" &&
        sed "s#@VERSION@#$(drm_package_version)#; s#@KERNELS@#$(drm_pattern | sed 's#[\\|]#\\&#g')#" "$HERE/dkms/dkms.conf" >"$package/dkms.conf" || return 1
    for series in $DRM_SERIES; do
        cp -r "$HERE/sources/linux-$series" "$package/" &&
            patch -d "$package/linux-$series" -p1 --quiet <"$DRM_PATCHES/$series.patch" || return 1
    done
}

drm_build() {
    local package=$DRM_PACKAGE/$(drm_package_version) kernel log=$DRM_STATE/$(drm_package_version)/build/make.log
    for kernel in "${DRM_KERNELS[@]}"; do
        say "Building the GPU scheduler for Linux $kernel."
        if ! dkms build --force "$package" -k "$kernel" </dev/null >"$1/build.log" 2>&1 ||
            ! dkms install --force "$package" -k "$kernel" </dev/null >>"$1/build.log" 2>&1; then
            tail -n 20 "$1/build.log" >&2
            [[ ! -f $log ]] || tail -n 20 "$log" >&2
            warn "The GPU scheduler could not be built for Linux $kernel."
            return 1
        fi
    done
}

drm_install() {
    local version
    version=$(drm_package_version)
    drm_write_package "$1/package" || { warn "The source could not be prepared."; return 1; }
    drm_uninstall || return 1
    if cp -r "$1/package" "$DRM_TREE-$version" && chown -R root:root "$DRM_TREE-$version" &&
        dkms add "$DRM_PACKAGE/$version" >/dev/null && drm_build "$1" && [[ $(drm_state) == complete ]]; then
        return 0
    fi
    drm_uninstall
    warn "The GPU scheduler is the original one again."
    return 1
}

drm_uninstall() {
    local version kernel failed=0
    while read -r version; do
        dkms remove "$DRM_PACKAGE/$version" --all >/dev/null 2>&1
        rm -rf "${DRM_TREE:?}-$version"
    done < <(drm_versions)

    # An interrupted build, or DKMS being gone, can leave the module behind.
    while read -r kernel; do
        [[ -z $(flow_in_module gpu_sched "$kernel") ]] || rm -f "$(modinfo -k "$kernel" -n gpu_sched)"
        drm_put_back "$kernel"
        [[ -d /lib/modules/$kernel ]] || continue
        depmod "$kernel"
        [[ -n $(modinfo -k "$kernel" -n gpu_sched 2>/dev/null) ]] ||
            { warn "The GPU scheduler of Linux $kernel is missing. Please reinstall this kernel before you restart."; failed=1; }
    done < <({
        kernels_with_module gpu_sched
        compgen -G "$DRM_STATE/original_module/*" | sed 's#.*/##'
    } | sort -u)
    rm -rf "${DRM_STATE:?}"
    return "$failed"
}

# DKMS moves the original module out of the way, and notes where it was.
drm_put_back() {
    local note place
    for note in "$DRM_STATE/original_module/$1"/*/*.origin; do
        [[ -f $note ]] || continue
        place=$(<"$note")
        [[ -e $place || ! -d $(dirname "$place") ]] || mv "${note%.origin}" "$place"
    done
}

drm_state() {
    local kernel current=0 any=0
    while read -r kernel; do
        [[ -z $(flow_in_module gpu_sched "$kernel") ]] || any=1
    done < <(kernels_with_module gpu_sched)
    for kernel in "${DRM_KERNELS[@]}"; do
        [[ $(flow_in_module gpu_sched "$kernel") != "$DRM_VERSION" ]] || current=$((current + 1))
    done

    if [[ -d $DRM_TREE-$(drm_package_version) && $current -gt 0 && $current -eq ${#DRM_KERNELS[@]} ]]; then echo complete
    elif [[ $any -eq 1 || -n $(drm_versions) ]]; then echo partial
    else echo none; fi
}

drm_running_version() { sed -n 's/^flow-//p' "$DRM_RUNNING/version" 2>/dev/null; }

drm_show_running() {
    local version state=off users
    users=$(drm_users)
    if [[ ! -d $DRM_RUNNING ]]; then
        say "Running scheduler:   none"
        return
    fi
    version=$(drm_running_version)
    [[ $(cat "$DRM_RUNNING/parameters/sched_policy") != "$DRM_POLICY_FLOW" ]] || state=on
    if [[ -n $version ]]; then version="with flow $version, turned $state"; else version="without flow"; fi
    say "Running scheduler:   $version, used by ${users:-no driver}"
}

drm_show_installed() {
    local kernel version note
    say "Installed scheduler:"
    while read -r kernel; do
        version=$(flow_in_module gpu_sched "$kernel")
        note=
        if [[ -z $version ]]; then
            if ! drm_is_supported "$kernel"; then note=", as this version of Linux is not supported"
            elif ! can_build_for "$kernel"; then note=", as its headers are not installed"; fi
        fi
        say "  Linux $kernel: ${version:+with flow }${version:-without flow}$note"
    done < <(kernels_with_module gpu_sched)
}

drm_show_verdict() {
    local running
    running=$(drm_running_version)
    case $(drm_state) in
    complete)
        if [[ $running == "$DRM_VERSION" ]]; then say "Flow is installed and running."
        else say "Flow $DRM_VERSION is installed. It starts with the next restart of the computer."; fi ;;
    partial)
        if [[ ${#DRM_KERNELS[@]} -eq 0 ]]; then say "Flow is installed, but there is no kernel left that it supports. Run uninstall to remove it."
        else say "Flow is only installed in part, or in another version. Run install to complete it, or uninstall to remove it."; fi ;;
    none)
        if [[ -n $running ]]; then say "Flow is not installed any more. It still runs until the next restart of the computer."
        else say "Flow is not installed."; fi ;;
    esac
}

drm_show() {
    drm_show_running
    drm_show_installed
    drm_show_verdict
}
