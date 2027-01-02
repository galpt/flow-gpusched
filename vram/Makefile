# SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Builds the Vulkan layer that manages the video memory of NVIDIA graphics cards.
#   make OUT=DIRECTORY

CC := cc
OUT := .
LIBRARY := $(OUT)/libVkLayer_flow_vram.so
SOURCES := layer.c flow_vram.c flow_lru.c
HEADERS := flow_vram.h flow_lru.h

$(LIBRARY): $(SOURCES) $(HEADERS)
	$(CC) -std=gnu11 -O2 -Wall -Wextra -fPIC -fvisibility=hidden -shared -pthread \
		-isystem include -Wl,-z,defs,-z,relro,-z,now -o $@ $(SOURCES)
