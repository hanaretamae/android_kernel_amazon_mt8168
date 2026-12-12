# SPDX-License-Identifier: GPL-2.0
ccflags-y += -I$(src)/include -I$(src)/include/trustzone
obj-$(CONFIG_MTK_MTEE) += mtk-mtee.o
mtk-mtee-y := tz_mod.o tz_system.o kree_mem.o tz_sys_ipc.o tz_irq.o tz_pm.o \
	      tz_clock.o tz_counter.o tz_ndbg.o
ccflags-y += -Wno-missing-prototypes -Wno-missing-declarations

mtk-mtee-y += tz_linear_stack.o tz_stack_call.o
mtk-mtee-y += tz_smc_alias.o
mtk-mtee-y += tz_gcpu.o
