# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(KERNELRELEASE),)
include $(src)/Kbuild
else
.PHONY: modules clean
modules clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(CURDIR) $@
endif
