# SPDX-FileCopyrightText: Copyright (c) 2026 Galih Tama <galpt@v.recipes>
# SPDX-License-Identifier: GPL-2.0-only
#
# Builds gpu-sched.ko alone, from the sources for the series of the kernel.

ifneq ($(KERNELRELEASE),)

tree := linux-$(VERSION).$(PATCHLEVEL)
sched := $(tree)/drivers/gpu/drm/scheduler

ifneq ($(CONFIG_DRM_SCHED),m)
$(error The GPU scheduler is not a module of this kernel)
endif

# Drivers contain structures of this header, so it has to be the same but for its
# comments.
fingerprint = $(CC) -fpreprocessed -dD -E -P -x c $(1) | sed 's/__rcu//g' | tr -s ' \t\n' ' ' | sha256sum
ifneq ($(shell $(call fingerprint,$(srctree)/include/drm/gpu_scheduler.h)),$(shell $(call fingerprint,$(src)/$(tree)/include/drm/gpu_scheduler.h)))
$(error The GPU scheduler of this kernel differs from the one in Linux $(VERSION).$(PATCHLEVEL))
endif

obj-m := gpu-sched.o
gpu-sched-y := $(addprefix $(sched)/,sched_main.o sched_fence.o sched_entity.o sched_rq.o sched_flow.o sched_suspend.o)

# The header with the trace points finds itself through a path from include/drm.
ccflags-y := -I$(src)/$(tree)/include/drm

else

KDIR ?= /lib/modules/$(shell uname -r)/build

ifneq ($(shell grep -s '^CONFIG_CC_IS_CLANG=y' $(KDIR)/.config $(KDIR)/include/config/auto.conf),)
compiler := LLVM=1
endif

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $(compiler) modules

.PHONY: module

endif
