# shellcheck shell=bash
# SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# The Vulkan layer that decides which memory of a game stays in the video memory. The
# driver with flow tells it what the graphics card uses, and without that driver the
# layer does nothing. Vulkan loads it into each program, as the file in
# /etc/vulkan/implicit_layer.d asks for.

readonly VRAM_SOURCE=$HERE/vram
readonly VRAM_DIRECTORY=/usr/local/lib/flow-gpusched
readonly VRAM_LIBRARY=$VRAM_DIRECTORY/libVkLayer_flow_vram.so
readonly VRAM_MANIFEST=/etc/vulkan/implicit_layer.d/flow_vram.json

vram_build() {
    local work=$1/vram
    need_tools cc make || return 1
    say "Building the layer for the video memory."
    mkdir "$work" &&
        make -C "$VRAM_SOURCE" OUT="$work" >"$work/build.log" 2>&1 ||
        { tail -n 20 "$work/build.log" >&2; warn "The layer for the video memory could not be built."; return 1; }
    sed "s#@LIBRARY@#$VRAM_LIBRARY#; s#@VERSION@#$FLOW_VERSION#" "$VRAM_SOURCE/flow_vram.json.in" >"$work/flow_vram.json"
}

# A running game keeps the library that it has loaded, so the file is replaced and not
# written over. The manifest comes last, as it makes Vulkan look for the library.
vram_install() {
    local work=$1/vram
    install -D -m 0755 "$work/$(basename "$VRAM_LIBRARY")" "$VRAM_LIBRARY.new" &&
        mv -f "$VRAM_LIBRARY.new" "$VRAM_LIBRARY" &&
        install -D -m 0644 "$work/flow_vram.json" "$VRAM_MANIFEST" ||
        { warn "The layer for the video memory could not be installed."; return 1; }
}

vram_remove() {
    rm -f "$VRAM_MANIFEST"
    rm -rf "${VRAM_DIRECTORY:?}"
}

# The version of flow that the installed layer came with, or nothing
vram_version() {
    [[ -f $VRAM_LIBRARY ]] && sed -n 's/.*"description": "flow-gpusched \([^:]*\):.*/\1/p' "$VRAM_MANIFEST" 2>/dev/null
}

vram_is_current() { [[ $(vram_version) == "$FLOW_VERSION" ]]; }

vram_is_left() { [[ -e $VRAM_MANIFEST || -e $VRAM_DIRECTORY ]]; }

vram_show() {
    local version
    version=$(vram_version)
    say "Video memory:      ${version:+managed by the layer of flow }${version:-not managed by flow}"
}
