# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Build values of the i.MX6Q SABRE Lite, included by the Makefile: what the build needs to know of
# this board only. A rule of every board stays in the Makefile, a parameter of the code in
# include/board_config.h.

# Code generation: Cortex-A9, ARM state, no FPU.
ARCH    := -mcpu=cortex-a9 -marm -mfloat-abi=soft
# Sources of the BSP (the network driver: configs/*.mk) in the order of the link: it places the
# code of the image. The common storage of core/ and the common console (bsp/common/) at their
# places in that order.
BSP_SRC := $(BSP)/cpu/startup.S $(BSP)/cpu/barrier.c $(BSP)/board/board_binding.c \
           $(BSP)/board/board_timing.c bsp/common/board/board_storage.c $(BSP)/board/bsp.c \
           $(BSP)/cpu/bsp_stack.c $(BSP)/board/bsp_stop.c \
           $(BSP)/clock/clock.c $(BSP)/clock/clock_calc.c bsp/common/console/console.c \
           $(BSP)/cpu/gic_calc.c $(BSP)/cpu/irq.c $(BSP)/cpu/l2c.c $(BSP)/cpu/cache_calc.c \
           $(BSP)/cpu/mmu.c $(BSP)/cpu/mmu_table.c $(BSP)/clock/timer.c $(BSP)/console/uart.c \
           $(BSP)/console/uart_calc.c $(BSP)/clock/wdog.c $(BSP)/clock/wdog_calc.c

# Stack frame check: a frame of at most the guard page minus the margin, opened from a stack pointer
# inside its stack area, cannot skip the guard page below the area (LLR-BSP-121). Page: the 4 KB
# small page of mmu.h (= and not :=, the Makefile reads mmu.h later). Margin in bytes: guard slot 8
# + largest store block 64, an STMDB of 16 registers. Bounds: the reviewed list of the assembly
# functions of cpu/startup.S, which have no .su data.
# Implements: LLR-BSP-242
STACK_GUARD_PAGE_BYTES = $(MMU_PAGE_BYTES)
STACK_FRAME_MARGIN := 72
STACK_BOUNDS := tools/check/stack_check/stack_bounds.txt
