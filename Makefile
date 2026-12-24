# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Build of the images for the i.MX6Q SABRE Lite, host tests and checks (make check: all of them).
# Toolchain pinned: Arm GNU Toolchain 15.2.Rel1 (TOOLCHAIN: its folder, CROSS: its command
# prefix).

TOOLCHAIN ?= $(HOME)/tools/arm-gnu-toolchain-15.2.rel1-x86_64-arm-none-eabi
CROSS     ?= $(TOOLCHAIN)/bin/arm-none-eabi-
CC        := $(CROSS)gcc
OBJCOPY   := $(CROSS)objcopy
SIZE      := $(CROSS)size

# Hardware configuration: configs/<CONFIG>.mk names the board, the network drivers and the netif
# binding (NET_SRC), nothing else. The link speed is no build value: it comes from the configuration
# table and is applied by netif_start() (bench images pass their own); the capacities of the storage
# of core/ are in board_config.h of the board.
CONFIG ?= sabrelite-1port

# Private tree or public copy: the public copy holds only the files public-paths.txt opens.
# docs/plans/ is tracked and never public, so it exists in every private checkout and in no public
# copy. In the private tree every target runs as written and a missing private file is an error; in
# the public copy a target that needs private files (board test scripts, trace check, object code
# checks, Python aid settings and the bench images bsp_test, enet_tx, enet_stop, es_tx_run and
# es_config_check) prints one SKIPPED line and exits 0 (PUBLIC_SKIP; the rules are chosen by
# ifneq ($(PRIVATE_TREE),)).
override PRIVATE_TREE := $(wildcard docs/plans/)
# Strict runs (TRACE_REQUIRED=1, for runs whose results are kept as evidence) never skip a check.
ifeq ($(PRIVATE_TREE)$(filter 1,$(TRACE_REQUIRED)),1)
$(error TRACE_REQUIRED=1 needs the private tree (no docs/plans/ here: a public copy skips private checks))
endif
PUBLIC_SKIP = @echo '$@: SKIPPED in the public copy (needs private files: $(1))'
# Plain make builds the image; the configuration stamp rule below must not become the default.
.DEFAULT_GOAL := all
include configs/$(CONFIG).mk

# Check of a decimal number given to make (bench switches): the digit test runs in make, so only
# digits reach the shell comparison.
num_digits_lo = $(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(1))))))
num_nondigits = $(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$(call num_digits_lo,$(1)))))))
# $(call num_ok,value,cap): "ok" when value is one word of digits without leading 0, at most 10
# digits and not above cap. $(and) stops at the first empty test, so the shell sees digits only.
# HASH: a '#' for $(shell) and $(error) texts (GNU Make before 4.3 reads a literal '#' inside a
# function call as the start of a comment, and the Makefile would not parse).
HASH := \#
COMMA := ,
# SPACE: one blank, for $(subst) (the comma separated BSP_TEST_END value text).
EMPTY :=
SPACE := $(EMPTY) $(EMPTY)
num_ok = $(and $(filter 1,$(words $(1))),$(if $(call num_nondigits,$(1)),,ok),$(if $(filter 0%,$(1)),,ok),$(shell v=$(1); [ $${$(HASH)v} -le 10 ] && [ "$$v" -le $(2) ] && echo ok))

# Product version: the file VERSION, exactly one line X.Y.Z, is the only place of the number; a
# release changes only this file (not from git: the image does not depend on the state of the
# checkout). Its first line and one line feed are compared with the whole file, so no other byte
# passes. The define reaches only the commands with lib/es_version.c; override: a value on the
# command line has no effect.
# Implements: LLR-LIB-012
override ES_VERSION := $(shell { IFS= read -r v < VERSION; } 2>/dev/null && \
                         printf '%s\n' "$$v" | cmp -s - VERSION && \
                         printf '%s\n' "$$v" | LC_ALL=C grep -Ex '[0-9]+\.[0-9]+\.[0-9]+')
ifeq ($(ES_VERSION),)
$(error VERSION: missing or not exactly one line X.Y.Z (three decimal numbers))
endif
override ES_VERSION_DEF := -DES_VERSION_TEXT='"$(ES_VERSION)"'

# Layout of a board BSP (checked by make source-layout): headers in include/, sources by hardware
# part in cpu/, clock/, console/, enet/ and board/, link.ld and target.mk in the board folder.
BSP   := bsp/$(BOARD)
BSP_INC := $(BSP)/include
# Build values of the board: ARCH (code generation), BSP_SRC (sources of the BSP),
# STACK_GUARD_PAGE_BYTES, STACK_FRAME_MARGIN and STACK_BOUNDS (stack frame check, checked below).
include $(BSP)/target.mk
BUILD := build
# Bench image: apps/<APP>/*.c (main.c and helper modules) linked with the BSP (default hello).
APP   ?= hello
TFTP_DIR ?= /srv/tftp

# Warning set of every C source of an image; a warning stops the build.
WARN    := -Wall -Wextra -Werror -Wconversion -Wsign-conversion -Wshadow \
           -Wstrict-prototypes -Wmissing-prototypes -Wcast-align -Wcast-qual -Wundef \
           -Wpointer-arith -Wswitch-default -Wswitch-enum -Wwrite-strings \
           -Wredundant-decls -Wnested-externs -Wold-style-definition \
           -Wdouble-promotion -Wformat=2 -Wvla -Wjump-misses-init -Wlogical-op
# Bench image bsp_test: its two cases that wait for the wrap of the 32-bit counter (about 24 min)
# run when BSP_TEST_WRAP is 1 (default); 0 gives the quick run. Passed only to the apps/bsp_test
# objects (and its MISRA run), not to airborne objects or the configuration stamp; its own stamp
# rebuilds them when it changes.
# Exactly one of the values 0, 1 (a second word would reach the compiler command line).
BSP_TEST_WRAP ?= 1
ifeq ($(and $(filter 1,$(words $(BSP_TEST_WRAP))),$(filter 0 1,$(BSP_TEST_WRAP))),)
$(error BSP_TEST_WRAP='$(BSP_TEST_WRAP)': allowed values are 0, 1)
endif
# Terminal case of bsp_test, run after its normal cases. BSP_TEST_END is exactly one of
#   none       (default) no terminal case, the image exits;
#   wdog       WDOG1 shortened while running: the board resets without an exit line;
#   abort      an asynchronous abort taken and reported, then the exit line and the reset;
#   reentry    an exception whose report faults: the second entry is silent, reset; the next run
#              checks the stack pattern the first one left;
#   idle       safe idle with WDOG1 enabled at wdog_init(): serviced, no reset;
#   guard      a stack guard word broken, then board_wdog_kick(): no service, fatal stop with code
#              0xE4 and the mask, exit line, reset;
#   gpage      a frame opened from the top of the SVC guard slot writes into the SVC guard page:
#              data abort reported, exit line rc 0xee, reset;
#   xn         a branch to a word in .data: prefetch abort reported, exit line rc 0xee, reset;
#   astack     as gpage, in abort mode with the abort guard slot and page: the exception entry
#              reloads sp, so the data abort is still reported;
#   resetinfo  kept reset information set and read back, then WDOG1 shortened as in wdog; the next
#              run reads the values at entry.
# Passed like BSP_TEST_WRAP, as its number in BSP_TEST_END_IDS, the one list of the values: the
# switch check, its error text, the number and the test-config cases are made from it.
BSP_TEST_END_IDS := none:0 wdog:1 abort:2 reentry:3 idle:4 guard:5 gpage:6 xn:7 astack:8 \
                    resetinfo:9
BSP_TEST_END_VALUES := $(foreach p,$(BSP_TEST_END_IDS),$(firstword $(subst :, ,$(p))))
BSP_TEST_END_TEXT := $(subst $(SPACE),$(COMMA)$(SPACE),$(BSP_TEST_END_VALUES))
BSP_TEST_END ?= none
ifeq ($(and $(filter 1,$(words $(BSP_TEST_END))),$(filter $(BSP_TEST_END_VALUES),$(BSP_TEST_END))),)
$(error BSP_TEST_END='$(BSP_TEST_END)': allowed values are $(BSP_TEST_END_TEXT))
endif
BSP_TEST_END_ID := $(patsubst $(BSP_TEST_END):%,%,$(filter $(BSP_TEST_END):%,$(BSP_TEST_END_IDS)))
BSP_TEST_DEFS := -DBSP_TEST_WRAP=$(BSP_TEST_WRAP)u -DBSP_TEST_END=$(BSP_TEST_END_ID)u
# Bench image enet_tx: link speed in Mb/s passed to netif_start(), 10 or 100 (default 100; the SABRE
# Lite BSP supports no 1000 Mb/s). Like BSP_TEST_WRAP: passed only to the apps/enet_tx objects (and
# its MISRA run), rebuilt by its own stamp; exactly one of the values (a second word would reach the
# compiler).
ENET_TX_SPEED ?= 100
ifeq ($(and $(filter 1,$(words $(ENET_TX_SPEED))),$(filter 10 100,$(ENET_TX_SPEED))),)
$(error ENET_TX_SPEED='$(ENET_TX_SPEED)': allowed values are 10, 100)
endif
ENET_TX_DEFS := -DENET_TX_SPEED=$(ENET_TX_SPEED)u
# -ffunction-sections: one section per function, so that --gc-sections drops every function an
# image does not call (e.g. ksz9021_ext_read() from images without a caller).
# -fno-optimize-crc: GCC 15 (-O2) replaces a bitwise CRC loop by a generated 1 KB table and bit
# reversals; the object code of es_crc32() (core/es_crc32.c) stays the bit loop of its source.
# -fstack-usage: one <object>.su file per C object (frame size of each function), read by the stack
# report of image-check (stack_check.sh); no effect on the object code.
CFLAGS  := $(ARCH) -std=c99 -O2 -g -ffreestanding -fno-common -ffunction-sections -fno-optimize-crc \
           -fstack-usage $(WARN) -I$(BSP_INC) -Ibsp/include -Icore/include -Ilib/include
ASFLAGS := $(ARCH) -g
# Header dependencies (build/<file>.d): an object is rebuilt when an included header changes,
# e.g. MMU_DMA_BASE in mmu.h. Dependency output only, no effect on the object code.
DEPFLAGS = -MMD -MP -MF $(@:.o=.d)
# DMA region of mmu.h (MMU_DMA_BASE, MMU_DMA_SIZE) passed to the linker script, which checks its
# DMA memory region against it (one source for the bus addresses and the placement); the same for
# the configuration region (MMU_CFG_BASE, MMU_CFG_SIZE) and the CFG memory region.
# $(call mmu_define,NAME): the value 0x... of the line '#define NAME 0x...u' of mmu.h.
mmu_define = $(shell sed -n 's/^$(HASH)define $(1)[[:space:]]*\(0x[0-9A-Fa-f]*\)u$$/\1/p' $(BSP_INC)/mmu.h)
# $(call cfg_define,NAME): the same for board_config.h, the one place of the build parameters of the
# board.
cfg_define = $(shell sed -n 's/^$(HASH)define $(1)[[:space:]]*\(0x[0-9A-Fa-f]*\)u$$/\1/p' $(BSP_INC)/board_config.h)
MMU_DMA_BASE := $(call mmu_define,MMU_DMA_BASE)
MMU_DMA_SIZE := $(call mmu_define,MMU_DMA_SIZE)
MMU_CFG_BASE := $(call mmu_define,MMU_CFG_BASE)
MMU_CFG_SIZE := $(call mmu_define,MMU_CFG_SIZE)
ifneq ($(words $(MMU_DMA_BASE) $(MMU_DMA_SIZE) $(MMU_CFG_BASE) $(MMU_CFG_SIZE)),4)
$(error $(BSP_INC)/mmu.h: MMU_DMA_BASE / MMU_DMA_SIZE / MMU_CFG_BASE / MMU_CFG_SIZE not found as '$(HASH)define NAME 0x...u')
endif
# RX DMA region of mmu.h (LLR-BSP-222, 224): size RX_DMA_BYTES (its line in board_config.h), base
# MMU_DMA_BASE - size, passed to the linker script, which checks its RXDMA memory region against
# them (rxdma-link-check passes its changed values to neg_link_case by the symbol names).
MMU_RXDMA_SIZE := $(call cfg_define,RX_DMA_BYTES)
ifneq ($(words $(MMU_RXDMA_SIZE)),1)
$(error $(BSP_INC)/board_config.h: RX_DMA_BYTES not found as '$(HASH)define RX_DMA_BYTES 0x...u')
endif
MMU_RXDMA_BASE := $(shell printf '0x%08X' $$(($(MMU_DMA_BASE) - $(MMU_RXDMA_SIZE))))
rxdma_defsym = -Wl,--defsym=__mmu_rxdma_base=$(1) -Wl,--defsym=__mmu_rxdma_size=$(2)
# Core memory region of mmu.h (LLR-BSP-236, 237): size CORE_MEM_BYTES (its line in
# board_config.h), base MMU_CFG_BASE + MMU_CFG_SIZE, passed to the linker script, which checks its
# CORE memory region against them and places the storage of core/ (board_storage.c) in it
# (core-link-check).
MMU_CORE_SIZE := $(call cfg_define,CORE_MEM_BYTES)
ifneq ($(words $(MMU_CORE_SIZE)),1)
$(error $(BSP_INC)/board_config.h: CORE_MEM_BYTES not found as '$(HASH)define CORE_MEM_BYTES 0x...u')
endif
MMU_CORE_BASE := $(shell printf '0x%08X' $$(($(MMU_CFG_BASE) + $(MMU_CFG_SIZE))))
core_defsym = -Wl,--defsym=__mmu_core_base=$(1) -Wl,--defsym=__mmu_core_size=$(2)
# VL, port and schedule entry capacities of the storage of core/ (LLR-BOARD-126; their lines in
# board_config.h) as options of the table tools (es_table_testdata.py, es_table_cross.py), which
# take the message and body elements from their copy of the values.
CORE_CAPS := $(call cfg_define,CORE_VL_CAP) $(call cfg_define,CORE_PORT_CAP) \
             $(call cfg_define,CORE_ENTRY_CAP)
ifneq ($(words $(CORE_CAPS)),3)
$(error $(BSP_INC)/board_config.h: CORE_VL_CAP / CORE_PORT_CAP / CORE_ENTRY_CAP not found as '$(HASH)define NAME 0x...u')
endif
CORE_CAP_OPTS := --max-vl $(word 1,$(CORE_CAPS)) --max-port $(word 2,$(CORE_CAPS)) \
                 --max-sched $(word 3,$(CORE_CAPS))
# TX pool of mmu.h (LLR-BSP-229..231): offset MMU_TX_POOL_OFFSET (its line in mmu.h) and size
# TX_POOL_BYTES (its line in board_config.h), base MMU_DMA_BASE + offset, passed to the linker
# script, which places mmu_tx_pool by the offset and checks it against base and size
# (txpool-link-check passes its changed values to neg_link_case by the symbol names).
MMU_TX_POOL_OFFSET := $(call mmu_define,MMU_TX_POOL_OFFSET)
TX_POOL_BYTES := $(call cfg_define,TX_POOL_BYTES)
ifneq ($(words $(MMU_TX_POOL_OFFSET) $(TX_POOL_BYTES)),2)
$(error $(BSP_INC)/mmu.h MMU_TX_POOL_OFFSET / $(BSP_INC)/board_config.h TX_POOL_BYTES not found as '$(HASH)define NAME 0x...u')
endif
MMU_TX_POOL_BASE := $(shell printf '0x%08X' $$(($(MMU_DMA_BASE) + $(MMU_TX_POOL_OFFSET))))
TXPOOL_DEFSYM := -Wl,--defsym=__mmu_tx_pool_offset=$(MMU_TX_POOL_OFFSET) \
                 -Wl,--defsym=__mmu_tx_pool_base=$(MMU_TX_POOL_BASE) \
                 -Wl,--defsym=__tx_pool_bytes=$(TX_POOL_BYTES)
# Bytes of one stack guard slot of bsp_stack.h (BSP_STACK_GUARD_BYTES) passed to the linker script,
# which stops the link when its STACK_GUARD_BYTES differs (one source for the slot size of the C
# write and check and of the layout).
STACK_GUARD_BYTES := $(shell sed -n 's/^$(HASH)define BSP_STACK_GUARD_BYTES[[:space:]]*\([0-9][0-9]*\)u$$/\1/p' $(BSP_INC)/bsp_stack.h)
ifneq ($(words $(STACK_GUARD_BYTES)),1)
$(error $(BSP_INC)/bsp_stack.h: BSP_STACK_GUARD_BYTES not found as '$(HASH)define BSP_STACK_GUARD_BYTES <n>u')
endif
GUARD_DEFSYM := -Wl,--defsym=__bsp_stack_guard_bytes=$(STACK_GUARD_BYTES)
# Page layout of the image section: page size, section size, image section base and the word count
# of the layout object mmu_image_layout of mmu.h, passed to the linker script, which stops the link
# when its PAGE_BYTES, IMAGE_SECTION_BYTES, the DDR origin or the emitted word count differ.
# MMU_SECTION_BYTES also gives the changed values of the negative links of image-check
# (cfg-link-check, layout-link-check).
MMU_PAGE_BYTES := $(call mmu_define,MMU_PAGE_BYTES)
MMU_IMAGE_SECTION_BASE := $(call mmu_define,MMU_IMAGE_SECTION_BASE)
MMU_SECTION_BYTES := $(call mmu_define,MMU_SECTION_BYTES)
MMU_LAYOUT_WORDS := $(shell sed -n 's/^$(HASH)define MMU_LAYOUT_WORDS[[:space:]]*\([0-9][0-9]*\)u$$/\1/p' $(BSP_INC)/mmu.h)
ifneq ($(words $(MMU_PAGE_BYTES) $(MMU_IMAGE_SECTION_BASE) $(MMU_SECTION_BYTES) $(MMU_LAYOUT_WORDS)),4)
$(error $(BSP_INC)/mmu.h: MMU_PAGE_BYTES / MMU_IMAGE_SECTION_BASE / MMU_SECTION_BYTES ('$(HASH)define NAME 0x...u') or MMU_LAYOUT_WORDS ('$(HASH)define NAME <n>u') not found)
endif
LAYOUT_DEFSYM := -Wl,--defsym=__mmu_page_bytes=$(MMU_PAGE_BYTES) \
                 -Wl,--defsym=__mmu_section_bytes=$(MMU_SECTION_BYTES) \
                 -Wl,--defsym=__mmu_image_section_base=$(MMU_IMAGE_SECTION_BASE) \
                 -Wl,--defsym=__mmu_layout_words=$(MMU_LAYOUT_WORDS)
# Frame limit of the stack-usage report: the guard page of the board minus its frame margin, so that
# no frame skips the guard page below its stack area; functions without .su data take their bound
# from the reviewed bound list. Page, margin and list are values of the board ($(BSP)/target.mk):
# make stops when one is missing, page or margin is no number of at most 10 digits (the shell would
# take such a word as 0, or wrap) or the limit is not above 0. The limit of the C frames is the
# compiler's: -Wstack-usage (with -Werror of WARN) stops every compile with a frame above
# STACK_MAX_FRAME or one that might be unbounded; the limit and the bound list are passed to every
# stack report (stack-check, run by image-check).
# Implements: LLR-BSP-212
ifneq ($(words $(STACK_GUARD_PAGE_BYTES))$(words $(STACK_FRAME_MARGIN))$(words $(STACK_BOUNDS)),111)
$(error $(BSP)/target.mk: not one value each for STACK_GUARD_PAGE_BYTES, STACK_FRAME_MARGIN and STACK_BOUNDS)
endif
ifneq ($(shell echo '$(strip $(STACK_GUARD_PAGE_BYTES)) $(strip $(STACK_FRAME_MARGIN))' | grep -cE '^(0x[0-9A-Fa-f]{1,8}|0|[1-9][0-9]{0,9}) (0x[0-9A-Fa-f]{1,8}|0|[1-9][0-9]{0,9})$$'),1)
$(error $(BSP)/target.mk: page $(STACK_GUARD_PAGE_BYTES) or margin $(STACK_FRAME_MARGIN) not a number)
endif
STACK_MAX_FRAME := $(shell echo $$(($(STACK_GUARD_PAGE_BYTES) - $(STACK_FRAME_MARGIN))) | grep -E '^[1-9][0-9]*$$')
ifeq ($(STACK_MAX_FRAME),)
$(error $(BSP)/target.mk: frame limit $(STACK_GUARD_PAGE_BYTES) - $(STACK_FRAME_MARGIN) not a number above 0)
endif
CFLAGS += -Wstack-usage=$(STACK_MAX_FRAME)
# Configuration region values of mmu.h passed to the linker script, which checks its CFG region
# against them (cfg-link-check passes its changed values to neg_link_case by the symbol names).
cfg_defsym = -Wl,--defsym=__mmu_cfg_base=$(1) -Wl,--defsym=__mmu_cfg_size=$(2)
# Bench image es_tx_run (transmit part of core/ with a test application): ES_TX_RUN_FAULT none
# (default) runs the measurement window and exits with the summary; stamp: after the window
# es_app_entry() does not return any more, so the liveness check stops and the watchdog resets the
# board (board-test-es-tx repeats this up to the accident limit); link and phy: link loss in a
# window of 20 s, cut by the board test script in the cable (link) or by the image at its PHY
# (phy); first: no fault, the window holds the first handler run after the start-up (exact-gap
# tables). Like ENET_TX_SPEED: passed only to the apps/es_tx_run objects (and its MISRA run) as
# -DES_TX_RUN_FAULT=0u to 4u, rebuilt by its own stamp; exactly one of the values.
ES_TX_RUN_FAULT ?= none
ifeq ($(and $(filter 1,$(words $(ES_TX_RUN_FAULT))),$(filter none stamp link phy first,$(ES_TX_RUN_FAULT))),)
$(error ES_TX_RUN_FAULT='$(ES_TX_RUN_FAULT)': allowed values are none, stamp, link, phy, first)
endif
ES_TX_RUN_CODE_none  := 0u
ES_TX_RUN_CODE_stamp := 1u
ES_TX_RUN_CODE_link  := 2u
ES_TX_RUN_CODE_phy   := 3u
ES_TX_RUN_CODE_first := 4u
ES_TX_RUN_DEFS := -DES_TX_RUN_FAULT=$(ES_TX_RUN_CODE_$(strip $(ES_TX_RUN_FAULT)))
# -Wl,--orphan-handling=error: an input section that link.ld does not name stops the link with an
# error naming it, instead of being placed by the linker's own rules.
# Implements: LLR-BSP-128
ORPHAN_FLAG := -Wl,--orphan-handling=error
# LDFLAGS_LINK: the link of an image without its map output (also used by the orphan fixture link
# of image-check, which must not overwrite the image map).
LDFLAGS_LINK := $(ARCH) -nostdlib -nostartfiles -T $(BSP)/link.ld \
           -Wl,--defsym=__mmu_dma_base=$(MMU_DMA_BASE) -Wl,--defsym=__mmu_dma_size=$(MMU_DMA_SIZE) \
           $(call cfg_defsym,$(MMU_CFG_BASE),$(MMU_CFG_SIZE)) \
           $(call rxdma_defsym,$(MMU_RXDMA_BASE),$(MMU_RXDMA_SIZE)) \
           $(call core_defsym,$(MMU_CORE_BASE),$(MMU_CORE_SIZE)) \
           $(TXPOOL_DEFSYM) $(GUARD_DEFSYM) $(LAYOUT_DEFSYM) \
           -Wl,--gc-sections -Wl,--no-warn-rwx-segments $(ORPHAN_FLAG)
LDFLAGS := $(LDFLAGS_LINK) -Wl,-Map=$(BUILD)/$(APP).map
# es_tx_run: every call of core/ to netif_tx_start() goes to the bench start wrapper
# (apps/es_tx_run/esr_wrap.c, __wrap_netif_tx_start), which calls the binding as
# __real_netif_tx_start (measurement window and start records; core/ unchanged); board_time_now()
# and es_sched_last_start() the same way (distance of a start to the last one).
ES_TX_RUN_WRAPS := netif_tx_start board_time_now es_sched_last_start
ifeq ($(APP),es_tx_run)
LDFLAGS += $(addprefix -Wl$(COMMA)--wrap=,$(ES_TX_RUN_WRAPS))
endif
# enet_stop: the PHY steps of enet_init() and enet_start() can be left out, the stop in enet_stop()
# and enet_init() is timed and the memory loaded in its wait (apps/enet_stop/probe.c); the driver
# objects are those of every other image.
ENET_STOP_WRAPS := enet_phy_reset ksz9021_set_skew ksz9021_power_down ksz9021_power_up \
                   ksz9021_set_speed enet_stop enet_init enet_ring_unreleased timer_ticks
ifeq ($(APP),enet_stop)
LDFLAGS += $(addprefix -Wl$(COMMA)--wrap=,$(ENET_STOP_WRAPS))
endif

# Every core/ module in every image, compiled with the airborne flags; --gc-sections drops the
# functions an image does not call. The two entry-point modules (es_sched_handler(),
# es_rx_service()) only in the images that do not define them themselves: the apps of
# APPS_OWN_ENTRIES (the bench images) link every other core/ module: CORE_NOENTRY_SRC for them,
# CORE_ALL_SRC for the others, in the image build (CORE_IMG_SRC) and the per-app misra run.
# Implements: LLR-CFG-029
CORE_ENTRY_SRC   := core/es_sched.c core/es_live.c
APPS_OWN_ENTRIES := hello enet_probe enet_tx enet_stop es_config_check bsp_test
CORE_ALL_SRC     := $(sort $(wildcard core/*.c))
CORE_NOENTRY_SRC := $(filter-out $(CORE_ENTRY_SRC),$(CORE_ALL_SRC))
CORE_IMG_SRC := $(if $(filter $(APP),$(APPS_OWN_ENTRIES)),$(CORE_NOENTRY_SRC),$(CORE_ALL_SRC))
# Every lib/ module (shared library of core/ and bsp/) in every image, compiled with the airborne
# flags (CFLAGS: lib/include on the include path of core/, bsp/ and apps/); --gc-sections drops the
# functions an image does not call.
# Implements: LLR-LIB-005
LIB_IMG_SRC := $(sort $(wildcard lib/*.c))
# es_config_check (clearing check of the storage) and bsp_test (time of the longest console drain)
# empty the caches with the function of enet_tx; enet_stop uses its memory load.
APP_SHARED_SRC_es_config_check := apps/enet_tx/cold.c
APP_SHARED_SRC_bsp_test := apps/enet_tx/cold.c
APP_SHARED_SRC_enet_stop := apps/enet_tx/cold.c
APP_SRC := $(BSP_SRC) $(NET_SRC) $(CORE_IMG_SRC) $(LIB_IMG_SRC) $(sort $(wildcard apps/$(APP)/*.c)) \
           $(APP_SHARED_SRC_$(APP))
APP_OBJ := $(patsubst %,$(BUILD)/%.o,$(APP_SRC))

# Objects are rebuilt when another configuration is selected (make CONFIG=... after a build) or the
# board gives another frame limit, other code generation flags or other sources (their order too: it
# is the order of the link).
CONFIG_ID    := $(CONFIG) $(STACK_MAX_FRAME) $(ARCH) $(BSP_SRC)
CONFIG_STAMP := $(BUILD)/config.stamp
BSP_TEST_STAMP := $(BUILD)/bsp_test.stamp
ENET_TX_STAMP  := $(BUILD)/enet_tx.stamp
ES_TX_RUN_STAMP := $(BUILD)/es_tx_run.stamp
ES_VERSION_STAMP := $(BUILD)/es_version.stamp
ifeq ($(filter clean,$(MAKECMDGOALS)),)
$(shell mkdir -p $(BUILD) && (echo '$(CONFIG_ID)' | cmp -s - $(CONFIG_STAMP) \
        || echo '$(CONFIG_ID)' > $(CONFIG_STAMP)))
$(shell echo '$(BSP_TEST_DEFS)' | cmp -s - $(BSP_TEST_STAMP) \
        || echo '$(BSP_TEST_DEFS)' > $(BSP_TEST_STAMP))
$(shell echo '$(ENET_TX_DEFS)' | cmp -s - $(ENET_TX_STAMP) \
        || echo '$(ENET_TX_DEFS)' > $(ENET_TX_STAMP))
$(shell echo '$(ES_TX_RUN_DEFS)' | cmp -s - $(ES_TX_RUN_STAMP) \
        || echo '$(ES_TX_RUN_DEFS)' > $(ES_TX_RUN_STAMP))
$(shell echo '$(ES_VERSION)' | cmp -s - $(ES_VERSION_STAMP) \
        || echo '$(ES_VERSION)' > $(ES_VERSION_STAMP))
endif
$(CONFIG_STAMP):
	@mkdir -p $(dir $@)
	echo '$(CONFIG_ID)' > $@
$(BSP_TEST_STAMP):
	@mkdir -p $(dir $@)
	echo '$(BSP_TEST_DEFS)' > $@
$(ENET_TX_STAMP):
	@mkdir -p $(dir $@)
	echo '$(ENET_TX_DEFS)' > $@
$(ES_TX_RUN_STAMP):
	@mkdir -p $(dir $@)
	echo '$(ES_TX_RUN_DEFS)' > $@
$(ES_VERSION_STAMP):
	@mkdir -p $(dir $@)
	echo '$(ES_VERSION)' > $@
# The version only for its object, compiled again when the content of VERSION changes.
$(BUILD)/lib/es_version.c.o: override CFLAGS += $(ES_VERSION_DEF)
$(BUILD)/lib/es_version.c.o: $(ES_VERSION_STAMP)

# Bench switches of apps/bsp_test, apps/enet_tx and apps/es_tx_run only (target-specific: their
# objects, not the airborne ones).
ifeq ($(APP),bsp_test)
$(filter $(BUILD)/apps/bsp_test/%,$(APP_OBJ)): CFLAGS += $(BSP_TEST_DEFS)
$(filter $(BUILD)/apps/bsp_test/%,$(APP_OBJ)): $(BSP_TEST_STAMP)
endif
ifeq ($(APP),enet_tx)
$(filter $(BUILD)/apps/enet_tx/%,$(APP_OBJ)): CFLAGS += $(ENET_TX_DEFS)
$(filter $(BUILD)/apps/enet_tx/%,$(APP_OBJ)): $(ENET_TX_STAMP)
endif
ifeq ($(APP),es_tx_run)
$(filter $(BUILD)/apps/es_tx_run/%,$(APP_OBJ)): CFLAGS += $(ES_TX_RUN_DEFS)
$(filter $(BUILD)/apps/es_tx_run/%,$(APP_OBJ)): $(ES_TX_RUN_STAMP)
endif

.PHONY: stack-fixture-check runtime-fixture-check
.PHONY: all clean tftp run py-lint py-cover sh-lint code-cover test-config-bench board-test-es-tx board-test-enet-tx board-test-enet-tx-link-down board-test-enet-stop board-test-es-config board-test-bsp-end test test-tables test-tools test-config misra check core-portable source-layout code-limits trace public-check image-check orphan-check \
        stack-check cfg-link-check rxdma-link-check core-link-check txpool-link-check layout-link-check
all: $(BUILD)/$(APP).bin

$(BUILD)/%.c.o: %.c $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD)/%.S.o: %.S $(CONFIG_STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(APP_OBJ:.o=.d)

# No -lgcc: no image uses a compiler runtime routine, so a call to one fails the link.
$(BUILD)/$(APP).elf: $(APP_OBJ) $(BSP)/link.ld
	$(CC) $(LDFLAGS) $(APP_OBJ) -o $@
	$(SIZE) $@

$(BUILD)/$(APP).bin: $(BUILD)/$(APP).elf
	$(OBJCOPY) -O binary $< $@

tftp: $(BUILD)/$(APP).bin
	cp $< $(TFTP_DIR)/$(APP).bin

# Bench only: board reservation and power. The commands board-run, board-power, board-link, bench-lock
# and sabre-link are tools of the test bench, not part of this tree. The board tests run their whole
# series under one reservation of the board (bench-lock), taken by the script of the series: no
# recipe calls bench-lock or the power tools itself, and no recipe line of a board target names the
# make variable MAKE, so a dry run (make -n, used by test-config) reaches neither. Board power:
# board-run powers the board off at its end; a script with a series of runs passes board-run
# --keep-on and powers the board off once at its end, on every outcome. Each script prints its
# verdict once, as its last line, after its clean-up (board off, host port back, cable closed); a
# failed clean-up is never a pass, also when it was the power-off by board-run.

# Bench only: load via U-Boot TFTP and run on the board (board-run).
# RUN_TIMEOUT_S: board-run time-out after go. Default 10 s; APP=es_tx_run 30 s (link wait and the
# window of 5.12 s), 45 s with ES_TX_RUN_FAULT=link or phy (window of 20 s); APP=es_config_check
# 30 s (its link wait alone takes up to 10 s, and the run must end on its own exit line with the PHY
# diagnosis); APP=bsp_test needs 1600 for the wait for the counter wrap.
# ES_TABLE: configuration table file loaded into the configuration region before the image
# (board-run --table at mmu.h MMU_CFG_BASE; the region keeps an old table across a warm reset, so
# a run that needs "no table" loads an all-zero file; board-run clears the region first and
# refuses a file larger than mmu.h MMU_CFG_SIZE). ES_TABLE reaches the recipe through the
# environment and is quoted there: one argument whatever characters the path holds.
ifeq ($(APP),es_config_check)
RUN_TIMEOUT_S ?= 30
endif
ifeq ($(APP),es_tx_run)
RUN_TIMEOUT_S ?= $(if $(filter link phy,$(ES_TX_RUN_FAULT)),45,30)
endif
RUN_TIMEOUT_S ?= 10
ES_TABLE ?=
run: export ES_TABLE := $(ES_TABLE)
run: $(BUILD)/$(APP).bin
	if [ -n "$$ES_TABLE" ]; then \
	  board-run -t $(RUN_TIMEOUT_S) --table "$$ES_TABLE" --table-addr $(MMU_CFG_BASE) \
	    --table-size $(MMU_CFG_SIZE) $<; \
	else board-run -t $(RUN_TIMEOUT_S) $<; fi

# The board tests below run in the private tree only (PRIVATE_TREE).
ifneq ($(PRIVATE_TREE),)
# Bench only: ENET board TX test: a check without a link before the start (the script cuts the cable
# by board-link between TFTP load and go; script status 3: not run, board-link missing), then capture,
# run, check. Needs APP=enet_tx; link speed of the image ENET_TX_SPEED (10 or 100; default 100).
# board-test-enet-tx-link-down: only the check without a link.
ifneq ($(filter board-test-enet-tx board-test-enet-tx-link-down,$(MAKECMDGOALS)),)
ifneq ($(APP),enet_tx)
$(error board-test-enet-tx needs APP=enet_tx)
endif
endif
board-test-enet-tx: $(BUILD)/$(APP).bin
	PYTHON=$(PYTHON) \
	  sh tools/bench/board_test/board_test_enet_tx.sh $< $(BUILD)/board-test-enet-tx

board-test-enet-tx-link-down: $(BUILD)/$(APP).bin
	PYTHON=$(PYTHON) \
	  sh tools/bench/board_test/board_test_enet_tx.sh --link-down $< $(BUILD)/board-test-enet-tx

# Bench only: ENET stop test, one run at 100 and 10 Mb/s with a capture: the driver is stopped at
# swept times after a frame start; script status 4: a finding, 1: the run is not valid or the
# clean-up failed. Needs APP=enet_stop.
ifneq ($(filter board-test-enet-stop,$(MAKECMDGOALS)),)
ifneq ($(APP),enet_stop)
$(error board-test-enet-stop needs APP=enet_stop)
endif
endif
board-test-enet-stop: $(BUILD)/$(APP).bin
	sh tools/bench/board_test/board_test_enet_stop.sh $< $(BUILD)/board-test-enet-stop

# Bench only: configuration table board test: one run of the image per test table of
# es_table_testdata.py (good at 10 and 100 Mb/s, maximal at the capacities of the board, region
# size, bad, all zero), each loaded with board-run --table at mmu.h MMU_CFG_BASE; checks the exit
# line, the network start with the table speed and the link up, the idle line with its rule code and
# detail (and the idle hold of one case), and the timed check of the maximal and region-size tables.
# Needs APP=es_config_check.
ifneq ($(filter board-test-es-config,$(MAKECMDGOALS)),)
ifneq ($(APP),es_config_check)
$(error board-test-es-config needs APP=es_config_check)
endif
endif
board-test-es-config: $(BUILD)/$(APP).bin
	PYTHON=$(PYTHON) ES_TABLE_ADDR=$(MMU_CFG_BASE) ES_TABLE_SIZE=$(MMU_CFG_SIZE) \
	  sh tools/bench/board_test/board_test_es_config.sh $< \
	  $(BUILD)/board-test-es-config $(CORE_CAP_OPTS) --region-bytes $(MMU_CFG_SIZE)

# Bench only: board test of the transmit part of core/. Needs APP=es_tx_run. Writes the TX test
# tables (es_table_testdata.py --tx, capacities passed) into
# $(BUILD)/board-test-es-tx[-stamp|-link|-phy|-first]/tables and runs, by ES_TX_RUN_FAULT: none,
# each table to run (10 and 100 Mb/s, exact gaps too: capture and es_tx_check.py) or to idle from a
# cold board; stamp, one reset after the other up to the accident limit of the table (board-run
# --keep-on per run, board-power off at the end); link and phy, the link loss runs at 100 and 10
# Mb/s (script status 3: a case not run, sabre-link or, for link, board-link missing); first, the
# exact-gap tables with the first handler run in the window, the board lines judged, not the capture.
ifneq ($(filter board-test-es-tx,$(MAKECMDGOALS)),)
ifneq ($(APP),es_tx_run)
$(error board-test-es-tx needs APP=es_tx_run)
endif
endif
board-test-es-tx: $(BUILD)/$(APP).bin
	PYTHON=$(PYTHON) ES_TABLE_ADDR=$(MMU_CFG_BASE) ES_TABLE_SIZE=$(MMU_CFG_SIZE) \
	  sh tools/bench/board_test/board_test_es_tx.sh $< \
	  $(BUILD)/board-test-es-tx$(addprefix -,$(filter-out none,$(ES_TX_RUN_FAULT))) $(ES_TX_RUN_FAULT) \
	  $(CORE_CAP_OPTS)

# Bench only: terminal case of bsp_test, APP=bsp_test with BSP_TEST_END other than none (the cases:
# at BSP_TEST_END above). The console of the run is time-stamped into
# $(BUILD)/board-test-bsp-end-<case>.log and judged by bsp_end_check.py; board-run also has to end
# with the status of the case (the script names it):
#   wdog       no image output after the marker line of the case, the loader banner of a watchdog
#              reset at least BSP_END_BANNER_MIN_S and at most BSP_END_BANNER_MAX_S after it; no
#              exit line, so board-run ends on its time-out BSP_END_RUN_S;
#   abort, guard, gpage, xn
#              after the marker line only the report of the case (exception with its fault status,
#              address and lr, or the broken stack guard) and the exit line rc 0xee (guard: 0xe4);
#              board-run stops there, so the reset after it is not judged;
#   astack     as gpage, and the reset must come within 10 s after the exit line, so from the WDOG1
#              time-out of 0.5 s of the stop step and not from the 128 s set by the case;
#   resetinfo  as wdog, the reset information read back equal to the values set;
#   reentry    as wdog, the second exception entry writes nothing;
#   idle       board-run watches the console for BSP_END_IDLE_HOLD_S after the idle line: at least
#              BSP_END_IDLE_MIN_S seconds (twice the 2 s time-out of WDOG1) without output, so no
#              reset.
# reentry, astack and resetinfo run the same image a second time without a power cycle
# (board-test-bsp-end-<case>-next.log): it must see a WDOG1 reset, and the stack pattern (reentry)
# or the reset information (resetinfo) left by the first run. A stack pattern lost as a whole,
# because the memory was not kept over the reset or the run of the loader, is inconclusive:
# reported, not a failure (the host test test_bsp_stop covers the second entry). For the second run
# the board stays on (board-run --keep-on) and is powered off once at the end.
BSP_END_RUN_S        ?= 40
BSP_END_BANNER_MIN_S ?= 0.4
# BSP_END_BANNER_MAX_S: measured 0.704 to 0.755 s from the marker line of case wdog to the banner
# (0.5 s time-out plus the loader start, poll resolution about 0.05 s); 1.0 s leaves 0.25 s and
# stays below the 2 s time-out WDOG1 has before the case, so a reset from a longer time-out fails.
BSP_END_BANNER_MAX_S ?= 1.0
BSP_END_IDLE_HOLD_S  ?= 10
BSP_END_IDLE_MIN_S   ?= 4
ifneq ($(filter board-test-bsp-end,$(MAKECMDGOALS)),)
ifneq ($(APP),bsp_test)
$(error board-test-bsp-end needs APP=bsp_test)
endif
ifeq ($(BSP_TEST_END),none)
$(error board-test-bsp-end needs BSP_TEST_END other than none)
endif
endif
board-test-bsp-end: $(BUILD)/$(APP).bin
	PYTHON='$(PYTHON)' BSP_END_RUN_S=$(BSP_END_RUN_S) BSP_END_BANNER_MIN_S=$(BSP_END_BANNER_MIN_S) \
	  BSP_END_BANNER_MAX_S=$(BSP_END_BANNER_MAX_S) BSP_END_IDLE_HOLD_S=$(BSP_END_IDLE_HOLD_S) \
	  BSP_END_IDLE_MIN_S=$(BSP_END_IDLE_MIN_S) \
	  sh tools/bench/board_test/board_test_bsp_end.sh $< $(BUILD) $(BSP_TEST_END)
else
# Public copy: the board tests need the bench images and the board test scripts, which are private.
board-test-enet-tx board-test-enet-tx-link-down board-test-enet-stop board-test-es-config \
board-test-es-tx board-test-bsp-end:
	$(call PUBLIC_SKIP,bench image and board test script)
endif

# ---------------------------------------------------------------- host checks
HOST_CC     ?= gcc
# HOST_COVER: --coverage in the measurement of code-cover (below), empty in every other build.
HOST_COVER  ?=
HOST_CFLAGS := -std=c99 -O0 -g -Wall -Wextra -Werror -Itests/unity -I$(BSP_INC) -Ibsp/include -Ilib/include \
               $(HOST_COVER)
UNITY_SRC   := tests/unity/unity.c

# One executable per test file: tests/<area>/test_<name>.c plus the code under test.
TEST_SRC_test_mmu_table  := tests/bsp/test_mmu_table.c $(BSP)/cpu/mmu_table.c
TEST_SRC_test_cache_calc := tests/bsp/test_cache_calc.c $(BSP)/cpu/cache_calc.c
TEST_SRC_test_clock_calc := tests/bsp/test_clock_calc.c $(BSP)/clock/clock_calc.c lib/udiv.c
# clock_calc with a fake udiv_u32() that refuses every division (link-time symbol of the test, not
# lib/udiv.c): the refusal branch of clock_div(); second build of the same test file.
TEST_SRC_test_clock_calc_refused := tests/bsp/test_clock_calc.c $(BSP)/clock/clock_calc.c
TEST_CFLAGS_test_clock_calc_refused := -DCLOCK_CALC_TEST_REFUSED
TEST_SRC_test_enet_ring  := tests/bsp/test_enet_ring.c $(BSP)/enet/enet_ring.c
TEST_SRC_test_mdio_frame := tests/bsp/test_mdio_frame.c $(BSP)/enet/mdio_frame.c
TEST_SRC_test_ksz9021    := tests/bsp/test_ksz9021.c $(BSP)/enet/ksz9021.c
TEST_SRC_test_gic_calc   := tests/bsp/test_gic_calc.c $(BSP)/cpu/gic_calc.c
TEST_SRC_test_wdog_calc  := tests/bsp/test_wdog_calc.c $(BSP)/clock/wdog_calc.c
TEST_SRC_test_uart_calc  := tests/bsp/test_uart_calc.c $(BSP)/console/uart_calc.c
# Console driver (uart.c) with the fake register file (as for test_enet below).
TEST_SRC_test_uart       := tests/bsp/test_uart.c tests/bsp/fake/fake_regs.c $(BSP)/console/uart.c \
                            $(BSP)/console/uart_calc.c
TEST_CFLAGS_test_uart    := -include tests/bsp/fake/regs.h
# Console of every board with fake UART functions; the test file includes console.c itself (it
# sets the free-running counts next to 2^32); a drain after each machine instruction of a put by the
# x86-64 trap flag (single_step.c, Linux x86-64 host).
TEST_SRC_test_console := tests/bsp/test_console.c tests/core/fake/single_step.c
TEST_CFLAGS_test_console := -Ibsp/common/console -Itests/core/fake
# Fatal stop step with fake mask, indication, watchdog and netif functions: three builds,
# one sequence of entries each (the entry count is a static of the code under test): first entry by
# bsp_fatal_stop(), first entry by bsp_quiet_stop() (bsp_exit(0)) followed by bsp_fatal_stop(), and
# the first two entries by bsp_quiet_stop().
TEST_SRC_test_bsp_stop         := tests/bsp/test_bsp_stop.c $(BSP)/board/bsp_stop.c
TEST_CFLAGS_test_bsp_stop      := -Icore/include
TEST_SRC_test_bsp_stop_quiet   := $(TEST_SRC_test_bsp_stop)
TEST_CFLAGS_test_bsp_stop_quiet := -Icore/include -DBSP_STOP_TEST_QUIET_FIRST
TEST_SRC_test_bsp_stop_quiet_twice := $(TEST_SRC_test_bsp_stop)
TEST_CFLAGS_test_bsp_stop_quiet_twice := -Icore/include -DBSP_STOP_TEST_QUIET_TWICE
# Stack guard words with the six guard slots of link.ld faked by objects of the test.
TEST_SRC_test_bsp_stack        := tests/bsp/test_bsp_stack.c $(BSP)/cpu/bsp_stack.c
# Board binding with fake BSP, netif and core entry point functions and the console module of every
# board (console.c) over fake UART functions.
TEST_SRC_test_board_binding   := tests/bsp/test_board_binding.c $(BSP)/board/board_binding.c \
                                 $(BSP)/board/board_timing.c bsp/common/console/console.c
TEST_CFLAGS_test_board_binding := -Icore/include
# Storage of core/ (common to every board, with the capacities of the board), under AddressSanitizer:
# its red zones show the length of each static array of board_storage().
TEST_SRC_test_board_storage     := tests/bsp/test_board_storage.c bsp/common/board/board_storage.c
TEST_CFLAGS_test_board_storage  := -Icore/include -fsanitize=address -fno-omit-frame-pointer
# ENET driver (enet.c and its part files) with the fake register file (tests/bsp/fake/regs.h,
# pre-included so that it replaces the real regs.h by its include guard; register model and access
# log in fake_regs.c), the real ring module and MDIO helper, and link-time fakes of the other
# collaborators in the test file (barriers, l2c_sync(), timer_*, clock_get(), ksz9021_*,
# enet_dma_*). Start path pieces are TX pool offsets: no host memory at the pool address needed.
TEST_SRC_test_enet   := tests/bsp/test_enet.c tests/bsp/fake/fake_regs.c $(BSP)/enet/enet.c \
                        $(BSP)/enet/enet_phy.c $(BSP)/enet/enet_tx_queue.c $(BSP)/enet/enet_tx_start.c \
                        $(BSP)/enet/enet_ring.c $(BSP)/enet/mdio_frame.c
TEST_CFLAGS_test_enet := -include tests/bsp/fake/regs.h
# GIC driver (irq.c) with the fake register file (pre-included as for test_enet) and the host
# assembler macros of tests/bsp/fake/cp15_host.h (pre-included; the CBAR read gives the test's
# fake_cbar, the CPSR read and mask instructions act on its fake_cpsr; x86-64 host;
# -fno-toplevel-reorder keeps the macros ahead of every function), with the real gic_calc.c.
TEST_SRC_test_irq    := tests/bsp/test_irq.c tests/bsp/fake/fake_regs.c $(BSP)/cpu/irq.c \
                        $(BSP)/cpu/gic_calc.c
TEST_CFLAGS_test_irq := -include tests/bsp/fake/regs.h -include tests/bsp/fake/cp15_host.h \
                        -fno-toplevel-reorder
# Watchdog module (wdog.c) with the fake register file (pre-included as for test_enet) and the real
# wdog_calc.c.
TEST_SRC_test_wdog   := tests/bsp/test_wdog.c tests/bsp/fake/fake_regs.c $(BSP)/clock/wdog.c \
                        $(BSP)/clock/wdog_calc.c
TEST_CFLAGS_test_wdog := -include tests/bsp/fake/regs.h
# netif binding with fake enet_* functions (the link speed is an argument of netif_start()): two
# builds, one TX layout each (one per board reset: the layout is state of the code under test);
# test_netif_1port_enet_full places as many VLs as the place table holds.
TEST_SRC_test_netif_1port_enet   := tests/bsp/test_netif_1port_enet.c $(BSP)/enet/netif_1port_enet.c \
                                    $(BSP)/enet/netif_1port_enet_tx_start.c
TEST_CFLAGS_test_netif_1port_enet := -Icore/include
TEST_SRC_test_netif_1port_enet_full   := $(TEST_SRC_test_netif_1port_enet)
TEST_CFLAGS_test_netif_1port_enet_full := -Icore/include -DNETIF_TEST_FULL_TABLE=1
# core/ modules (hardware independent): only core/include on the include path.
TEST_SRC_test_es_byteorder   := tests/core/test_es_byteorder.c core/es_byteorder.c
TEST_CFLAGS_test_es_byteorder := -Icore/include
TEST_SRC_test_es_crc32       := tests/core/test_es_crc32.c core/es_crc32.c
TEST_CFLAGS_test_es_crc32    := -Icore/include
# Storage of core/ for host tests (tests/core/fake/fake_storage.c: board_storage() with capacities
# chosen by the test, each array a heap block of its exact size), under AddressSanitizer.
TEST_SRC_test_fake_storage    := tests/core/test_fake_storage.c tests/core/fake/fake_storage.c
TEST_CFLAGS_test_fake_storage := -Icore/include -Itests/core/fake -fsanitize=address \
                                 -fno-omit-frame-pointer
# Transmit modules of core/ with the fakes of tests/core/fake/ (decoded tables, board services,
# netif body pieces; link-time symbols); the sizes of the fake tables are in fake_config.h;
# test_es_txport under AddressSanitizer (read bound of es_txport_find()), with a schedule-level
# preemption after each machine instruction of a write by the x86-64 trap flag (single_step.c, Linux
# x86-64 host); test_es_txport_steps is the second build for the stepped tests (whole write calls),
# with -O2 as the image. The modules with arrays in the storage of the board (es_txport, es_tx,
# es_sched) get a fake one of exactly the size of the table (storage_fit.h), under AddressSanitizer.
TEST_SRC_test_es_accident    := tests/core/test_es_accident.c core/es_accident.c \
                                tests/core/fake/fake_board.c tests/core/fake/fake_config.c
TEST_CFLAGS_test_es_accident := -Icore/include -Itests/core/fake
ES_TXPORT_SRC := core/es_txport.c core/es_txport_write.c core/es_txport_sent.c
TEST_SRC_test_es_txport      := tests/core/test_es_txport.c $(ES_TXPORT_SRC) core/es_byteorder.c \
                                tests/core/fake/fake_board.c tests/core/fake/fake_config.c \
                                tests/core/fake/fake_netif.c tests/core/fake/fake_storage.c \
                                tests/core/fake/single_step.c
TEST_CFLAGS_test_es_txport   := -Icore/include -Itests/core/fake \
                                -fsanitize=address -fno-omit-frame-pointer
TEST_SRC_test_es_txport_steps    := $(TEST_SRC_test_es_txport)
TEST_CFLAGS_test_es_txport_steps := -Icore/include -Itests/core/fake \
                                    -O2 -fdata-sections -DTXPORT_STEPS_BUILD=1
# Frame start of a TX entry with the fake decoded tables and link-time fakes in the test file of
# netif, es_txport, es_accident, es_sched and board_time_now().
TEST_SRC_test_es_tx          := tests/core/test_es_tx.c core/es_tx.c tests/core/fake/fake_config.c \
                                tests/core/fake/fake_storage.c lib/count64.c
TEST_CFLAGS_test_es_tx       := -Icore/include -Itests/core/fake \
                                -fsanitize=address -fno-omit-frame-pointer
# Schedule handler, liveness check, main loop and start-up, each with the fake decoded tables and
# link-time fakes in its test file of the board services and the other modules of core/ (the main
# loop ended by longjmp() from the fake es_app_entry()).
TEST_SRC_test_es_sched       := tests/core/test_es_sched.c core/es_sched.c tests/core/fake/fake_config.c \
                                tests/core/fake/fake_storage.c lib/count64.c
TEST_CFLAGS_test_es_sched    := -Icore/include -Itests/core/fake \
                                -fsanitize=address -fno-omit-frame-pointer
TEST_SRC_test_es_live        := tests/core/test_es_live.c core/es_live.c tests/core/fake/fake_config.c
TEST_CFLAGS_test_es_live     := -Icore/include -Itests/core/fake
TEST_SRC_test_es_main        := tests/core/test_es_main.c core/es_main.c
TEST_CFLAGS_test_es_main     := -Icore/include -Itests/core/fake
TEST_SRC_test_es_start       := tests/core/test_es_start.c core/es_start.c core/es_byteorder.c \
                                tests/core/fake/fake_config.c
TEST_CFLAGS_test_es_start    := -Icore/include -Itests/core/fake
# Host integration of the transmit modules: the real modules with the fake decoded tables, the kept
# reset information of fake_board.c and the netif/board model of tests/core/fake/netif_model.c (one
# controller per network), under AddressSanitizer; fake tables for a table of 16385 VLs.
TEST_SRC_test_es_tx_core     := tests/core/test_es_tx_core.c core/es_start.c core/es_sched.c \
                                core/es_tx.c $(ES_TXPORT_SRC) core/es_accident.c core/es_main.c \
                                core/es_live.c core/es_byteorder.c tests/core/fake/fake_config.c \
                                tests/core/fake/fake_board.c tests/core/fake/netif_model.c \
                                tests/core/fake/fake_storage.c lib/count64.c
TEST_CFLAGS_test_es_tx_core  := -Icore/include -Itests/core/fake -DFAKE_CFG_VLS=16385u \
                                -fsanitize=address -fno-omit-frame-pointer
# Configuration table check with a storage of the capacities of the board (CORE_CAPS), of small ones
# and of the largest ones an ES can have (counts at and above the capacities in every build; arrays
# and tables of up to 65535 records, every entry time of a schedule of 65535 entries).
# test_es_config and test_es_config_wide run under AddressSanitizer (-fsanitize=address, needs
# libasan of the host compiler): every table is checked in a heap copy of exactly region bytes, so a
# read beyond the region aborts the test (read bound of the check), and every storage array is a
# heap block of its exact size (tests/core/fake/fake_storage.c).
# The fixtures need 3 VLs, 3 ports and 130 entries (#error in the test file otherwise).
test_caps = -DTEST_VL_CAP=$(1)u -DTEST_PORT_CAP=$(2)u -DTEST_ENTRY_CAP=$(3)u
ES_CONFIG_SRC := core/es_config.c core/es_config_vl.c core/es_config_port.c core/es_config_entry.c \
                 core/es_config_sort.c core/es_config_time.c core/es_config_board.c
TEST_SRC_test_es_config       := tests/core/test_es_config.c $(ES_CONFIG_SRC) core/es_byteorder.c \
                                 core/es_crc32.c lib/udiv.c tests/core/fake/fake_storage.c
TEST_SRC_test_es_config_small := $(TEST_SRC_test_es_config)
TEST_SRC_test_es_config_wide  := $(TEST_SRC_test_es_config)
TEST_CFLAGS_test_es_config     = -Icore/include -Itests/core/fake \
                                 $(call test_caps,$(word 1,$(CORE_CAPS)),$(word 2,$(CORE_CAPS)),$(word 3,$(CORE_CAPS))) \
                                 -fsanitize=address -fno-omit-frame-pointer
TEST_CFLAGS_test_es_config_small = -Icore/include -Itests/core/fake \
                                   $(call test_caps,3,3,130)
TEST_CFLAGS_test_es_config_wide  = -Icore/include -Itests/core/fake \
                                   $(call test_caps,65534,65535,65535) \
                                   -fsanitize=address -fno-omit-frame-pointer
# Fourth build with the small capacities and a fake udiv_u32() of the test file that refuses the
# divisions of a mode set per case (link-time symbol, lib/udiv.c not linked, like
# test_clock_calc_refused): the refusal outcome of frames(m, v) of the transmit storage and receive
# buffer rules (LLR-CFG-039, LLR-CFG-053, LLR-LIB-003); every other case runs with the fake's real
# quotient.
TEST_SRC_test_es_config_refused := tests/core/test_es_config.c $(ES_CONFIG_SRC) \
                                   core/es_byteorder.c core/es_crc32.c \
                                   tests/core/fake/fake_storage.c
TEST_CFLAGS_test_es_config_refused = $(TEST_CFLAGS_test_es_config_small) -DES_CONFIG_TEST_REFUSED
# Duplicate rules of the table check (LLR-CFG-020.9, LLR-CFG-021.12..14) against a pairwise search
# in the test file, on generated tables; each table with a storage of exactly its counts, under
# AddressSanitizer; -O2 for the run time of the pairwise searches.
TEST_SRC_test_es_config_dups := tests/core/test_es_config_dups.c $(ES_CONFIG_SRC) \
                                core/es_byteorder.c core/es_crc32.c lib/udiv.c \
                                tests/core/fake/fake_storage.c
TEST_CFLAGS_test_es_config_dups := -Icore/include -Itests/core/fake -O2 \
                                   -fsanitize=address -fno-omit-frame-pointer
# Test frames of the board TX test image enet_tx.
TEST_SRC_test_tx_frame   := tests/apps/test_tx_frame.c apps/enet_tx/tx_frame.c
TEST_CFLAGS_test_tx_frame := -Iapps/enet_tx
# Conversions, records, verdict and planned times of the release time step of the same image.
TEST_SRC_test_release    := tests/apps/test_release.c apps/enet_tx/release.c lib/udiv.c
TEST_CFLAGS_test_release := -Iapps/enet_tx -I$(BSP_INC)
# Stop times of the ENET stop test (image enet_stop).
TEST_SRC_test_sweep      := tests/apps/test_sweep.c apps/enet_stop/sweep.c lib/udiv.c
TEST_CFLAGS_test_sweep   := -Iapps/enet_stop
# Word functions of the check that startup clears the storage of core/ (image es_config_check).
TEST_SRC_test_core_clear := tests/apps/test_core_clear.c apps/es_config_check/core_clear.c
TEST_CFLAGS_test_core_clear := -Iapps/es_config_check -fsanitize=address -fno-omit-frame-pointer
# Start wrapper of the bench image es_tx_run (bench code; window and start records), under
# AddressSanitizer (records of a layout VL at and above its limit ESR_VL_MAX), with a handler run
# after each machine instruction of a read (single_step.c, Linux x86-64 host).
TEST_SRC_test_esr_wrap    := tests/apps/test_esr_wrap.c apps/es_tx_run/esr_wrap.c lib/udiv.c \
                             tests/core/fake/single_step.c
TEST_CFLAGS_test_esr_wrap := -Iapps/es_tx_run -Icore/include -Itests/core/fake \
                             -fsanitize=address -fno-omit-frame-pointer
# Messages of the transmit example, main.c included by the test, under AddressSanitizer (a text or a
# length changed by a reader must not leave the text or the message buffer).
TEST_SRC_test_tx_example := tests/apps/test_tx_example.c
TEST_CFLAGS_test_tx_example := -Iapps/tx_example -Icore/include -Ibsp/include \
                               -fsanitize=address -fno-omit-frame-pointer
# lib/ modules (pure, portable; lib/include is on the include path of every host test, HOST_CFLAGS).
TEST_SRC_test_udiv       := tests/lib/test_udiv.c lib/udiv.c
TEST_SRC_test_count64    := tests/lib/test_count64.c lib/count64.c
TEST_SRC_test_es_logo    := tests/lib/test_es_logo.c lib/es_logo.c lib/es_version.c
TEST_CFLAGS_test_es_logo := -DES_LOGO_REF='"tests/lib/es_logo.txt"' $(ES_VERSION_DEF)
TEST_SRC_test_es_version := tests/lib/test_es_version.c lib/es_version.c
TEST_CFLAGS_test_es_version := $(ES_VERSION_DEF)

TESTS := $(BUILD)/host/test_mmu_table $(BUILD)/host/test_cache_calc $(BUILD)/host/test_clock_calc \
         $(BUILD)/host/test_clock_calc_refused $(BUILD)/host/test_enet_ring \
         $(BUILD)/host/test_mdio_frame $(BUILD)/host/test_ksz9021 \
         $(BUILD)/host/test_gic_calc $(BUILD)/host/test_wdog_calc $(BUILD)/host/test_uart_calc \
         $(BUILD)/host/test_uart $(BUILD)/host/test_console \
         $(BUILD)/host/test_bsp_stop $(BUILD)/host/test_bsp_stop_quiet \
         $(BUILD)/host/test_bsp_stop_quiet_twice $(BUILD)/host/test_bsp_stack \
         $(BUILD)/host/test_board_binding $(BUILD)/host/test_board_storage \
         $(BUILD)/host/test_netif_1port_enet $(BUILD)/host/test_netif_1port_enet_full \
         $(BUILD)/host/test_enet $(BUILD)/host/test_irq \
         $(BUILD)/host/test_wdog \
         $(BUILD)/host/test_es_byteorder $(BUILD)/host/test_es_crc32 \
         $(BUILD)/host/test_fake_storage \
         $(BUILD)/host/test_es_accident $(BUILD)/host/test_es_txport \
         $(BUILD)/host/test_es_txport_steps $(BUILD)/host/test_es_tx \
         $(BUILD)/host/test_es_sched $(BUILD)/host/test_es_live $(BUILD)/host/test_es_main \
         $(BUILD)/host/test_es_start $(BUILD)/host/test_es_tx_core \
         $(BUILD)/host/test_es_config $(BUILD)/host/test_es_config_small \
         $(BUILD)/host/test_es_config_wide $(BUILD)/host/test_es_config_refused \
         $(BUILD)/host/test_es_config_dups $(BUILD)/host/test_udiv $(BUILD)/host/test_count64 \
         $(BUILD)/host/test_es_logo $(BUILD)/host/test_es_version
# Host tests of bench image code (tests/apps/, private): only in the private tree.
TESTS_BENCH := $(BUILD)/host/test_tx_frame $(BUILD)/host/test_release $(BUILD)/host/test_sweep \
               $(BUILD)/host/test_core_clear \
               $(BUILD)/host/test_esr_wrap $(BUILD)/host/test_tx_example
TESTS += $(if $(PRIVATE_TREE),$(TESTS_BENCH))

# Header dependencies (build/host/<test>.dep, from -MM): a test is rebuilt when a header included by
# its sources changes. The .dep file adds what the sources include as prerequisites, so the compiler
# gets the sources of the test (HOST_TEST_SRC), not the prerequisites: a test may include a .c file.
# -MP gives each header an empty rule and HOST_DEP_SOURCES each source, so a file moved or deleted
# since the last build stops no make (the rule names the sources of now). A program without its .dep
# is built again (host-dep-missing), so no header is missed. The .dep is removed first and written
# to $@.dep.new, moved in place only after the program is built: a failed step (a missing header, a
# compile error) leaves no .dep, so the next make builds the program again and never takes an old
# program for up to date by a cut .dep.
HOST_TEST_SRC = $(TEST_SRC_$(notdir $@)) $(UNITY_SRC)
HOST_DEP_SOURCES = printf '%s:\n' $(1) >>$@.dep.new
.PHONY: host-dep-missing
host-dep-missing:
.SECONDEXPANSION:
$(TESTS): $$(TEST_SRC_$$(notdir $$@)) $(UNITY_SRC) $$(if $$(wildcard $$@.dep),,host-dep-missing)
	@mkdir -p $(dir $@)
	@rm -f $@.dep
	$(HOST_CC) $(HOST_CFLAGS) $(TEST_CFLAGS_$(notdir $@)) -MM -MP -MT $@ $(HOST_TEST_SRC) >$@.dep.new
	@$(call HOST_DEP_SOURCES,$(HOST_TEST_SRC))
	$(HOST_CC) $(HOST_CFLAGS) $(TEST_CFLAGS_$(notdir $@)) $(HOST_TEST_SRC) -o $@
	@mv -f $@.dep.new $@.dep

-include $(TESTS:=.dep)
# The capacities of test_es_config are compiler options read from board_config.h of the selected
# board.
$(BUILD)/host/test_es_config: $(CONFIG_STAMP) $(BSP_INC)/board_config.h
$(BUILD)/host/test_es_logo $(BUILD)/host/test_es_version: $(ES_VERSION_STAMP)

# Table cross-check: host program tests/core/es_table_cross.c (not Unity) with es_config_check() of
# core/ with a storage of the given capacities, under AddressSanitizer like test_es_config (each
# table in a heap buffer of exactly MMU_CFG_SIZE bytes); es_table_cross.py writes the test tables of
# es_table_testdata.py with the arguments of board-test-es-config into build/host/tables/ (the
# message and body elements of the target are the generator's copy of the SABRE Lite values), runs
# the program per target (manifest class ok, idle, idlehold and region: the SABRE Lite values; max:
# MAX_TARGET) and compares every result with the manifest; before it ProgramTest of
# test_es_table_cross.py runs the program on bad command lines and files. make test runs test-tables
# after the Unity tests (the command only there).
ES_TABLE_CROSS     := $(BUILD)/host/es_table_cross
ES_TABLE_CROSS_SRC := tests/core/es_table_cross.c $(ES_CONFIG_SRC) core/es_byteorder.c \
                      core/es_crc32.c lib/udiv.c tests/core/fake/fake_storage.c
ES_TABLE_CROSS_CFLAGS = -Icore/include -Itests/core/fake -fsanitize=address -fno-omit-frame-pointer
# The compiler gets ES_TABLE_CROSS_SRC, not the prerequisites (the .dep adds headers), as the tests.
$(ES_TABLE_CROSS): $(ES_TABLE_CROSS_SRC) $(if $(wildcard $(ES_TABLE_CROSS).dep),,host-dep-missing)
	@mkdir -p $(dir $@)
	@rm -f $@.dep
	$(HOST_CC) $(HOST_CFLAGS) $(ES_TABLE_CROSS_CFLAGS) -MM -MP -MT $@ $(ES_TABLE_CROSS_SRC) >$@.dep.new
	@$(call HOST_DEP_SOURCES,$(ES_TABLE_CROSS_SRC))
	$(HOST_CC) $(HOST_CFLAGS) $(ES_TABLE_CROSS_CFLAGS) $(ES_TABLE_CROSS_SRC) -o $@
	@mv -f $@.dep.new $@.dep
-include $(ES_TABLE_CROSS).dep
TEST_TABLES_CMD = $(PY) tools/tables/es_table_cross/es_table_cross.py --program $(ES_TABLE_CROSS) \
	  --outdir $(BUILD)/host/tables $(CORE_CAP_OPTS) --region-bytes $(MMU_CFG_SIZE)
# The TX test tables of the es_tx_run board test (es_table_testdata.py --tx), same capacities.
TEST_TX_TABLES_CMD = $(PY) tools/tables/es_table_cross/es_table_cross.py --program $(ES_TABLE_CROSS) \
	  --outdir $(BUILD)/host/tx-tables $(CORE_CAP_OPTS) --region-bytes $(MMU_CFG_SIZE) --tx
# The table of the image tx_example (es_table_testdata.py --example), same capacities. It has no
# manifest, so its folder is emptied first: an old table is never taken for the new one.
EXAMPLE_TABLE_DIR := $(BUILD)/host/example-table
TEST_EXAMPLE_TABLE_CMD = $(PY) tools/tables/es_table_cross/es_table_cross.py --program $(ES_TABLE_CROSS) \
	  --outdir $(EXAMPLE_TABLE_DIR) $(CORE_CAP_OPTS) --region-bytes $(MMU_CFG_SIZE) --example

# The test tables for a board of small capacities: the same rules at and one above other limits.
TEST_SMALL_TABLES_CMD = $(PY) tools/tables/es_table_cross/es_table_cross.py --program $(ES_TABLE_CROSS) \
	  --outdir $(BUILD)/host/small-tables --max-vl 3 --max-port 3 --max-sched 130 --max-msg 1026 \
	  --max-body 1026 --region-bytes 4096

# One run target per host test binary (test-run-<name>), in the order of TESTS in a serial make;
# test-tables runs after all of them passed (recursive make in the recipe of test, so a standalone
# make test-tables does not run them).
TEST_RUNS := $(patsubst $(BUILD)/host/%,test-run-%,$(TESTS))
.PHONY: $(TEST_RUNS)
$(TEST_RUNS): test-run-%: $(BUILD)/host/%
	@echo "== $<"; $<

test: $(TEST_RUNS) $(ES_TABLE_CROSS)
	@$(MAKE) --no-print-directory test-tables

test-tables: $(ES_TABLE_CROSS)
	@echo "== test-tables"
	ES_TABLE_CROSS_PROGRAM=$(ES_TABLE_CROSS) $(PY) tools/tables/es_table_cross/test_es_table_cross.py ProgramTest
	$(TEST_TABLES_CMD)
	$(TEST_SMALL_TABLES_CMD)
	$(TEST_TX_TABLES_CMD)
	rm -rf $(EXAMPLE_TABLE_DIR)
	$(TEST_EXAMPLE_TABLE_CMD)

# Host verification tools (tools/, Python 3 standard library) and their tests, one folder per tool.
PYTHON ?= python3
# A host tool run without writing bytecode (__pycache__) into tools/.
PY = PYTHONDONTWRITEBYTECODE=1 $(PYTHON)

# One unittest discover per test_*.py of tools/ in its own folder (test-tools-<module>; module names
# are unique in tools/), in name order in a serial make. Exit status 5 (no test in the module: a
# shared helper module such as test_es_table_testdata_common.py) passes; any other non-zero status
# fails.
TOOL_TEST_FILES := $(wildcard tools/*/test_*.py tools/*/*/test_*.py)
TOOL_TESTS := $(sort $(notdir $(TOOL_TEST_FILES)))
TOOL_TEST_RUNS := $(TOOL_TESTS:%.py=test-tools-%)
.PHONY: $(TOOL_TEST_RUNS)
$(TOOL_TEST_RUNS): test-tools-%:
	@echo "== test-tools $(filter %/$*.py,$(TOOL_TEST_FILES))"
	$(PY) -m unittest discover -s $(dir $(filter %/$*.py,$(TOOL_TEST_FILES))) -p '$*.py' || [ $$? -eq 5 ]

# The judge of the ENET stop test is a shell script with awk, its test too (private tree only).
.PHONY: test-enet-stop-check
test-enet-stop-check:
	@$(if $(PRIVATE_TREE),sh tools/bench/enet_stop_check/test_enet_stop_check.sh,:)

test-tools: $(TOOL_TEST_RUNS) test-enet-stop-check

# Structural coverage of the host tests: lines and branches of core/, bsp/ and lib/ that they reach
# (an aid, no verification result rests on it). code-cover builds and runs the programs COVER_TESTS
# with the counters of the compiler in a folder of its own, which it removes first: gcovr would
# report old build data as code never run. A failed program fails the target. Then gcovr (the venv
# PYAIDS, below) writes the report cover.json and pages to read (html/index.html); --no-markers: no
# comment in the code can take a line out. The option for suspicious hits: the programs that step
# through single instructions count a line more than 2^32 times, which gcovr would take for an
# error. Last, code_cover.py prints the lines, functions and branches reached per folder (the pages
# count four branches twice) and compares the report and the sources with the list of the places no
# test reaches, each with its reason (tools/check/code_cover/cover_gaps.txt): a gap not listed or
# listed without a gap fails. Without the venv, without gcovr and in the public copy as sh-lint;
# chosen by make, so make -n runs nothing.
# COVER_TESTS: every host test but the two programs built with -O2. Merged and moved code spoils the
# counts per line there, and every source they build is in another program at -O0 too.
COVER_TESTS := $(filter-out %/test_es_txport_steps %/test_es_config_dups,$(TESTS))
COVER_DIR   := $(BUILD)/cover
# The gcov of the host compiler: gcc and gcov, gcc-14 and gcov-14.
HOST_GCOV   ?= $(subst gcc,gcov,$(HOST_CC))
PYAIDS      ?= $(HOME)/work/pyaids

ifeq ($(PRIVATE_TREE),)
code-cover:
	$(call PUBLIC_SKIP,tools/check/code_cover)
else ifeq ($(wildcard $(PYAIDS)/.),)
code-cover:
	@if [ '$(TRACE_REQUIRED)' = 1 ]; then \
	  echo 'code-cover: FAILED (TRACE_REQUIRED=1, no Python aids at $(PYAIDS))'; exit 1; fi; \
	echo 'code-cover: SKIPPED (no Python aids at $(PYAIDS))'
else ifeq ($(wildcard $(PYAIDS)/bin/gcovr),)
code-cover:
	@echo 'code-cover: no gcovr in $(PYAIDS)/bin'; exit 2
else
code-cover:
	rm -rf $(COVER_DIR)
	@$(MAKE) --no-print-directory BUILD=$(COVER_DIR) HOST_COVER=--coverage \
	  $(COVER_TESTS:$(BUILD)/host/%=test-run-%)
	@mkdir -p $(COVER_DIR)/html
	'$(PYAIDS)/bin/gcovr' --root . --filter core/ --filter bsp/ --filter lib/ --no-markers \
	  --gcov-executable '$(HOST_GCOV)' --gcov-suspicious-hits-threshold 0 \
	  --json-pretty --json $(COVER_DIR)/cover.json --html-details $(COVER_DIR)/html/index.html \
	  $(COVER_DIR)/host
	$(PY) tools/check/code_cover/code_cover.py $(COVER_DIR)/cover.json
endif

# Python development aids (ruff, mypy, coverage) in the venv PYAIDS, their versions pinned with
# hashes; they help the development, no verification result rests on them. py-lint, a part of
# `make check`, first runs py_inventory.py: every *.py of the tree is linted or on the list of
# private files not reworked yet, which only shrinks, then tool_register_check.py: every *.py
# belongs to one entry of the register of tools, and py_rules_check.py: file length, unit suffixes
# of names and named constants, on the files the inventory prints (all three without the venv too).
# Then it runs ruff check, ruff format and mypy on the same files (by hand on FILES, refused with
# check) and fails if any fails. py-cover measures the branch coverage of the tests PY_COVER_TESTS
# (unittest patterns in tools/) over the files PY_COVER_FILES (coverage --include patterns), by
# default those of the public tools. Without the venv each prints one SKIPPED line and exits 0,
# py-lint after the inventory; with TRACE_REQUIRED=1 (strict runs never skip) py-lint fails then.
# A venv without an aid fails (status 2). Caches and data under $(BUILD).
PY_COVER_TESTS ?= test_include_check.py test_es_table_cross*.py \
                  test_public_check*.py test_es_table_testdata*.py
PY_COVER_FILES ?= tools/check/include_check/include_check.py tools/tables/es_table_cross/es_table_cross*.py \
                  tools/check/public_check/public_check*.py tools/tables/es_table_testdata/es_table_*.py
PY_COVER_TEST_FILES = $(wildcard $(addprefix tools/*/*/,$(PY_COVER_TESTS)) $(addprefix tools/hooks/,$(PY_COVER_TESTS)))
PY_COVER_UNKNOWN = $(strip $(foreach t,$(PY_COVER_TESTS),$(if $(wildcard tools/*/*/$(t) tools/hooks/$(t)),,$(t))))
PY_COVER_DATA = $(BUILD)/py-cover/.coverage
# The import path of mypy: every folder of tools/ with a Python file.
PY_TOOL_PATH = $(subst $(SPACE),:,$(patsubst %/,%,$(sort $(dir $(wildcard tools/*/*.py tools/*/*/*.py)))))

py-lint:
	@if [ -z '$(PRIVATE_TREE)' ]; then \
	  echo 'py-lint: SKIPPED in the public copy (needs private files: tools/config/ruff.toml)'; exit 0; fi; \
	files=$$($(PY) tools/check/py_inventory/py_inventory.py) || exit 1; \
	$(PY) tools/check/tool_register_check/tool_register_check.py || exit 1; \
	$(PY) tools/check/py_rules_check/py_rules_check.py $$files || exit 1; \
	if [ ! -d '$(PYAIDS)' ]; then \
	  if [ '$(TRACE_REQUIRED)' = 1 ]; then \
	    echo 'py-lint: FAILED (TRACE_REQUIRED=1, no Python aids at $(PYAIDS))'; exit 1; fi; \
	  echo 'py-lint: SKIPPED (no Python aids at $(PYAIDS))'; exit 0; fi; \
	for aid in ruff mypy; do [ -x '$(PYAIDS)/bin/'$$aid ] || \
	  { echo "py-lint: no $$aid in $(PYAIDS)/bin"; exit 2; }; done; \
	files="$(or $(FILES),$$files)"; rc=0; \
	echo "py-lint: $$(echo $$files | wc -w) files"; \
	echo '== ruff check'; \
	'$(PYAIDS)/bin/ruff' check --config tools/config/ruff.toml --cache-dir $(BUILD)/ruff $$files || rc=1; \
	echo '== ruff format --check'; \
	'$(PYAIDS)/bin/ruff' format --config tools/config/ruff.toml --cache-dir $(BUILD)/ruff --check \
	  $$files || rc=1; \
	echo '== mypy --strict'; \
	MYPYPATH='$(PY_TOOL_PATH)' '$(PYAIDS)/bin/mypy' --strict --python-version 3.12 --cache-dir $(BUILD)/mypy \
	  $$files || rc=1; \
	exit $$rc

py-cover:
	@if [ -z '$(PRIVATE_TREE)' ]; then \
	  echo 'py-cover: SKIPPED in the public copy (needs private files: Python aid settings)'; exit 0; fi; \
	if [ ! -d '$(PYAIDS)' ]; then \
	  echo 'py-cover: SKIPPED (no Python aids at $(PYAIDS))'; exit 0; fi; \
	[ -x '$(PYAIDS)/bin/coverage' ] || { echo "py-cover: no coverage in $(PYAIDS)/bin"; exit 2; }; \
	[ -z '$(PY_COVER_UNKNOWN)' ] || { echo 'py-cover: no test file $(PY_COVER_UNKNOWN) in tools/'; exit 2; }; \
	mkdir -p $(dir $(PY_COVER_DATA)) && rm -f $(PY_COVER_DATA) && \
	for t in $(PY_COVER_TEST_FILES); do \
	  PYTHONDONTWRITEBYTECODE=1 '$(PYAIDS)/bin/coverage' run --append --branch \
	    --data-file=$(PY_COVER_DATA) -m unittest discover -s $$(dirname $$t) -p $$(basename $$t) || \
	    [ $$? -eq 5 ] || exit 1; done && \
	'$(PYAIDS)/bin/coverage' report -m --data-file=$(PY_COVER_DATA) \
	  --include=$(subst $(SPACE),$(COMMA),$(strip $(PY_COVER_FILES)))

# shellcheck (a development aid in the venv PYAIDS too, pinned as shellcheck-py) on the shell
# scripts of tools/ and the push hook, warnings and errors (-S warning), the sourced
# files followed in each script that sources them (-x -P SCRIPTDIR). A part of `make
# check`. Without the venv or in the public copy as py-lint: one SKIPPED line and exit 0, with
# TRACE_REQUIRED=1 a failure; a venv without shellcheck fails (status 2).
# The file list is fixed (override): a command-line SH_LINT_FILES cannot narrow the lint.
override SH_LINT_FILES := $(sort $(wildcard tools/*/*/*.sh)) tools/hooks/pre-push

sh-lint:
	@if [ -z '$(PRIVATE_TREE)' ]; then \
	  echo 'sh-lint: SKIPPED in the public copy (needs private files: the board scripts)'; exit 0; fi; \
	if [ ! -d '$(PYAIDS)' ]; then \
	  if [ '$(TRACE_REQUIRED)' = 1 ]; then \
	    echo 'sh-lint: FAILED (TRACE_REQUIRED=1, no Python aids at $(PYAIDS))'; exit 1; fi; \
	  echo 'sh-lint: SKIPPED (no Python aids at $(PYAIDS))'; exit 0; fi; \
	[ -x '$(PYAIDS)/bin/shellcheck' ] || { echo "sh-lint: no shellcheck in $(PYAIDS)/bin"; exit 2; }; \
	echo "sh-lint: $(words $(SH_LINT_FILES)) files"; \
	'$(PYAIDS)/bin/shellcheck' -x -P SCRIPTDIR -S warning $(SH_LINT_FILES)

# Trace between the low-level requirements and the code: every function names the requirements it
# implements (the tag line above it). The requirements are not public: CERT is the folder that holds their
# requirements/ folder (empty: the default place of trace_check.py). Without them the check prints a
# SKIPPED notice; with TRACE_REQUIRED=1 (a strict run, which skips no check) it fails.
CERT ?=
TRACE_REQUIRED ?=

ifneq ($(PRIVATE_TREE),)
trace:
	$(PYTHON) tools/check/trace_check/trace_check.py $(if $(CERT),--req $(CERT)/requirements) $(if $(filter 1,$(TRACE_REQUIRED)),--required)
else
# Public copy: no trace check (trace_check.py and the requirements are private).
trace:
	$(call PUBLIC_SKIP,trace check and requirements)
endif

# Public check of the paths public-paths.txt opens (public_check.py); the closed pattern file
# local/public-closed.txt is required with TRACE_REQUIRED=1, else its scan is skipped with a notice.
public-check:
	$(PY) tools/check/public_check/public_check.py $(if $(filter 1,$(TRACE_REQUIRED)),--required)

# No link speed from the build (it is a value of the configuration table, applied by netif_start()):
# no NETIF_A_SPEED in any command of the image build, of core-portable and of misra, for the default
# image and for enet_tx (dry run, every printed command).
NO_SPEED_APPS := hello $(if $(PRIVATE_TREE),enet_tx)
# Bench switch ENET_TX_SPEED (enet_tx): exactly one of 10, 100, else make stops with its error
# message (a make failure without it does not count as a rejection); the values and the default 100
# reach every apps/enet_tx compile command and no other one; a changed value rebuilds the
# apps/enet_tx objects and only them (its stamp; objects of a dry run faked newer than the stamps).
# The default case of every switch runs make with MAKEFLAGS cleared and the switch removed from the
# environment (a value given on the command line of this run is exported to its recipes).
ETX_BAD  := 0 99 1000 1001 '' '10 100' 0100 '100 -DUNREVIEWED=1'
ETX_GOOD := 10 100
ETX_ERR  := allowed values are 10, 100
ETX_TMP  := $(BUILD)/test-config-enet-tx
# Bench switch ES_TX_RUN_FAULT (es_tx_run): exactly one of none, stamp, link, phy, first, else make
# stops with its error message; none (and the default) reaches every apps/es_tx_run compile command
# as -DES_TX_RUN_FAULT=0u, stamp as 1u, link as 2u, phy as 3u, first as 4u, and no other compile
# command; a changed value rebuilds the apps/es_tx_run objects and only them (its stamp). The link
# of es_tx_run carries -Wl,--wrap= of the three functions of ES_TX_RUN_WRAPS, the link of hello
# none.
ERF_BAD  := '' 0 1 2 STAMP NONE LINK 'none stamp' 'link phy' 'stamp -DUNREVIEWED=1'
ERF_GOOD := none:0 stamp:1 link:2 phy:3 first:4 default:0
ERF_ERR  := allowed values are none, stamp, link, phy, first
ERF_TMP  := $(BUILD)/test-config-es-tx-run
# Bench switch BSP_TEST_WRAP (bsp_test): exactly one of 0, 1, else make stops with its error message
# (a second word would reach the compiler command line); 0 and 1 reach the bsp_test compile commands.
WRAP_BAD  := 2 '' '0 1' '0 -DUNREVIEWED=1' 01
WRAP_GOOD := 0 1
WRAP_ERR  := allowed values are 0, 1
# Bench switch BSP_TEST_END (bsp_test terminal case): exactly one of none, wdog, abort, reentry,
# idle, guard, gpage, xn, astack, resetinfo, else make stops with its error message; the value
# reaches every apps/bsp_test compile command as -DBSP_TEST_END=<n>u (none 0, wdog 1, abort 2,
# reentry 3, idle 4, guard 5, gpage 6, xn 7, astack 8, resetinfo 9; default none) and no other
# compile command; a changed value rebuilds the apps/bsp_test objects and only them (its stamp).
END_BAD  := '' x WDOG ABORT REENTRY IDLE GUARD GPAGE XN ASTACK 1 2 3 4 5 6 7 8 re-entry g-page \
            a-stack 'none wdog' 'wdog abort' 'reentry idle' 'guard idle' 'gpage xn' 'xn astack' \
            'abort -DUNREVIEWED=1' 'idle -DUNREVIEWED=1' 'xn -DUNREVIEWED=1' 'astack -DUNREVIEWED=1' \
            RESETINFO 9 reset-info 'astack resetinfo' 'resetinfo -DUNREVIEWED=1'
END_GOOD := $(BSP_TEST_END_IDS) default:0
END_ERR  := allowed values are $(BSP_TEST_END_TEXT)
END_TMP  := $(BUILD)/test-config-bsp-end
# Every C compile command of the image (dry run in $out) carries the flag $want as a whole word;
# $what names the case in the error message.
CC_FLAG_CHECK = cn=$$(printf '%s\n' "$$out" | grep -c -- ' -c .*\.c -o ' || true); \
  cm=$$(printf '%s\n' "$$out" | grep -- ' -c .*\.c -o ' | grep -c -- " $$want " || true); \
  if [ "$$cn" -eq 0 ] || [ "$$cn" -ne "$$cm" ]; then \
    echo "test-config: $$what: $$cm of $$cn C compile commands with $$want"; exit 1; fi

# File VERSION (product version): contents (printf formats, the first an empty file) that must stop
# make with its error message, as a missing file does.
VER_BAD := '' '\n' '1.2\n' '1.2.3.4\n' '1..3\n' '1.2.x\n' 'v1.2.3\n' '1.2.3-rc1\n' ' 1.2.3\n' '1.2.3 \n' \
           '1.2.3\r\n' '1.2.3\000\n' '1.2.3\n4.5.6\n' '1.2.3\n\n' '1.2.3'
VER_ERR := VERSION: missing or not exactly one line X.Y.Z
VER_TMP := $(BUILD)/test-config-version
# Build checks of mmu.h: copies of mmu.h and board_config.h with one value replaced in the header
# that defines it (NAME=value=error text, '~' for a blank; a value 0x...u or <n>u) must stop a host
# compile of mmu.h with that #error; the unchanged copies compile.
MMU_BAD := MMU_DMA_BASE=0x4FF80000u=not~a~whole~number~of~1~MB~sections \
           MMU_DEV_SIZE=0x0FF80000u=not~a~whole~number~of~1~MB~sections \
           MMU_DMA_SIZE=0x00000000u=a~region~size~is~0 \
           MMU_DMA_BASE=0x10000000u=a~region~size~is~0 \
           MMU_DEV_SIZE=0x10000000u=the~device~region~does~not~end \
           MMU_DMA_SIZE=0xB0200000u=the~DMA~region~ends~above~2^32 \
           MMU_CFG_BASE=0x4FF00000u=MMU_CFG_BASE/MMU_CFG_SIZE~not~whole~sections \
           MMU_CFG_SIZE=0x00080000u=MMU_CFG_BASE/MMU_CFG_SIZE~not~whole~sections \
           MMU_IMAGE_SECTION_BASE=0x10880000u=MMU_IMAGE_SECTION_BASE~not~a~whole~DDR \
           MMU_IMAGE_SECTION_BASE=0x11000000u=MMU_IMAGE_SECTION_BASE~not~a~whole~DDR \
           MMU_IMAGE_SECTION_BASE=0x0FF00000u=MMU_IMAGE_SECTION_BASE~not~a~whole~DDR \
           MMU_PAGE_BYTES=0x00001100u=page~size~or~layout~word~count \
           MMU_PAGE_BYTES=0x00002000u=page~size~or~layout~word~count \
           MMU_LAYOUT_WORDS=12u=page~size~or~layout~word~count \
           RX_DMA_BYTES=0x00000000u=RX_DMA_BYTES~is~0~or~not~a~whole~number \
           RX_DMA_BYTES=0x00180000u=RX_DMA_BYTES~is~0~or~not~a~whole~number \
           RX_DMA_BYTES=0x3EB00000u=the~RX~DMA~region~starts~below~the~end~of~the~core~memory~region \
           RX_DMA_BYTES=0x3EF00000u=the~RX~DMA~region~starts~below~the~end~of~the~core~memory~region \
           CORE_MEM_BYTES=0x00000000u=CORE_MEM_BYTES~is~0~or~not~a~whole~number \
           CORE_MEM_BYTES=0x00180000u=CORE_MEM_BYTES~is~0~or~not~a~whole~number \
           CORE_MEM_BYTES=0x3EE00000u=the~RX~DMA~region~starts~below~the~end~of~the~core~memory~region \
           CORE_MEM_BYTES=0x3EF00000u=the~RX~DMA~region~starts~below~the~end~of~the~core~memory~region \
           TX_POOL_BYTES=0x00000000u=or~TX_POOL_BYTES~or~MMU_TX_POOL_OFFSET~not~a~multiple~of~16 \
           TX_POOL_BYTES=0x00000008u=or~TX_POOL_BYTES~or~MMU_TX_POOL_OFFSET~not~a~multiple~of~16 \
           MMU_TX_POOL_OFFSET=0x00010008u=or~TX_POOL_BYTES~or~MMU_TX_POOL_OFFSET~not~a~multiple~of~16 \
           TX_POOL_BYTES=0x000F0010u=the~TX~pool~ends~above~the~DMA~region \
           MMU_TX_POOL_OFFSET=0x00100010u=the~TX~pool~ends~above~the~DMA~region
# Boundary values that must still compile (NAME=value): the largest RX DMA region, starting exactly
# at the end of the core memory region, the smallest and the largest core memory, the latter ending
# exactly at the start of the RX DMA region, and the largest TX pool, ending exactly at the end of
# the DMA region (an off-by-one of the mmu.h check stops them). CORE_MEM_BYTES 0x3EE00000 and
# 0x3EF00000 above: the core memory ends at and above the base of the DMA region.
MMU_GOOD := RX_DMA_BYTES=0x3EA00000u CORE_MEM_BYTES=0x00100000u CORE_MEM_BYTES=0x3ED00000u \
            TX_POOL_BYTES=0x000F0000u
# Bounds of the storage capacities (board_storage.c): copies of board_storage.c and board_config.h
# with the whole value of one #define replaced (CORE_MSG_CAP and CORE_BODY_CAP are expressions):
# each capacity at both ends of its range and one past it, the message and the body elements one at
# a time, each with its own error text; then both through TX_POOL_BYTES (48 bytes each: 1, 65535, 0
# and 65536).
STORAGE_GOOD := CORE_VL_CAP=0x00000001u CORE_VL_CAP=0x0000FFFEu CORE_PORT_CAP=0x00000001u \
                CORE_PORT_CAP=0x0000FFFFu CORE_ENTRY_CAP=0x00000001u CORE_ENTRY_CAP=0x0000FFFFu \
                CORE_MSG_CAP=0x00000001u CORE_MSG_CAP=0x0000FFFFu CORE_BODY_CAP=0x00000001u \
                CORE_BODY_CAP=0x0000FFFFu TX_POOL_BYTES=0x00000030u TX_POOL_BYTES=0x002FFFF0u
STORAGE_BAD  := CORE_VL_CAP=0x00000000u=CORE_VL_CAP~out~of~range~1..65534 \
                CORE_VL_CAP=0x0000FFFFu=CORE_VL_CAP~out~of~range~1..65534 \
                CORE_PORT_CAP=0x00000000u=CORE_PORT_CAP~out~of~range~1..65535 \
                CORE_PORT_CAP=0x00010000u=CORE_PORT_CAP~out~of~range~1..65535 \
                CORE_ENTRY_CAP=0x00000000u=CORE_ENTRY_CAP~out~of~range~1..65535 \
                CORE_ENTRY_CAP=0x00010000u=CORE_ENTRY_CAP~out~of~range~1..65535 \
                CORE_MSG_CAP=0x00000000u=CORE_MSG_CAP~out~of~range~1..65535 \
                CORE_MSG_CAP=0x00010000u=CORE_MSG_CAP~out~of~range~1..65535 \
                CORE_BODY_CAP=0x00000000u=CORE_BODY_CAP~out~of~range~1..65535 \
                CORE_BODY_CAP=0x00010000u=CORE_BODY_CAP~out~of~range~1..65535 \
                TX_POOL_BYTES=0x00000020u=CORE_BODY_CAP~out~of~range~1..65535 \
                TX_POOL_BYTES=0x00300000u=CORE_BODY_CAP~out~of~range~1..65535
# The smallest body slot of board_config.h (ENET_BODY_SLOT_MIN_BYTES, LLR-NETIF-116) against the
# smallest body and the piece alignment, in the TX layout binding compiled with the changed copy of
# board_config.h first on the include path (the binding includes it before enet.h and mmu.h, which
# include it beside them): the board value passes; below the body, one alignment above and not a
# multiple of the alignment stop the compile.
SLOT_GOOD := ENET_BODY_SLOT_MIN_BYTES=48u
SLOT_BAD  := ENET_BODY_SLOT_MIN_BYTES=32u=ENET_BODY_SLOT_MIN_BYTES~is~not~the~rounded~smallest~body \
             ENET_BODY_SLOT_MIN_BYTES=64u=ENET_BODY_SLOT_MIN_BYTES~is~not~the~rounded~smallest~body \
             ENET_BODY_SLOT_MIN_BYTES=56u=ENET_BODY_SLOT_MIN_BYTES~is~not~the~rounded~smallest~body

# Bounds of the console buffer and the drain cap (console.c), in the same way.
CONSOLE_GOOD := CONSOLE_BUF_BYTES=1024u CONSOLE_BUF_BYTES=65536u CONSOLE_DRAIN_MAX_BYTES=1u
CONSOLE_BAD  := CONSOLE_BUF_BYTES=512u=CONSOLE_BUF_BYTES~not~a~power~of~two \
                CONSOLE_BUF_BYTES=3000u=CONSOLE_BUF_BYTES~not~a~power~of~two \
                CONSOLE_BUF_BYTES=131072u=CONSOLE_BUF_BYTES~not~a~power~of~two \
                CONSOLE_DRAIN_MAX_BYTES=0u=CONSOLE_DRAIN_MAX_BYTES~out~of~range~1..32 \
                CONSOLE_DRAIN_MAX_BYTES=33u=CONSOLE_DRAIN_MAX_BYTES~out~of~range~1..32

# One bound check of test-config on a changed copy of board_config.h, one case at a time: $(1)
# folder below $(BUILD)/test-config, $(2) file copied there first (or none), $(3) the bad cases
# NAME=VALUE=TEXT (TEXT with ~ for a blank: the error the failed compile must print), $(4) the good
# cases NAME=VALUE (marked GOOD: the compile must pass, judged by its exit status alone), $(5) the
# compile command (object to /dev/null; $$tmp the folder), $(6) the file named in the lines, $(7)
# its check. NAME has one define line in board_config.h; the copy must hold it with VALUE as its
# whole value (a good VALUE equal to that of the board passes too).
define TEST_CONFIG_BOUNDS
@set -e; tmp=$(BUILD)/test-config/$(1); mkdir -p $$tmp; $(if $(2),cp $(2) $$tmp/;) \
for c in $(3) $(4:%=%=GOOD); do \
  name=$$(echo "$$c" | cut -d= -f1); val=$$(echo "$$c" | cut -d= -f2); \
  text=$$(echo "$$c" | cut -d= -f3 | tr '~' ' '); \
  n=$$(grep -c "^.define $$name[[:space:]]" $(BSP_INC)/board_config.h || :); \
  if [ "$$n" != 1 ]; then echo "test-config: board_config.h: $$name in $$n define lines, not 1"; exit 1; fi; \
  sed "s/^\(.define $$name[[:space:]]\).*/\1$$val/" $(BSP_INC)/board_config.h > $$tmp/board_config.h; \
  if ! grep -qx ".define $$name[[:space:]]$$val" $$tmp/board_config.h; \
  then echo "test-config: board_config.h: $$name not replaced"; exit 1; fi; \
  if err=$$($(5) -o /dev/null 2>&1); then ok=1; else ok=0; fi; \
  if [ "$$text" = GOOD ]; then \
    if [ $$ok -ne 1 ]; then echo "test-config: $(6): $$name=$$val refused: $$err"; exit 1; fi; continue; fi; \
  if [ $$ok -eq 1 ]; then echo "test-config: $(6): $$name=$$val accepted"; exit 1; fi; \
  case "$$err" in *"$$text"*) ;; \
  *) echo "test-config: $(6): $$name=$$val: not '$$text' but: $$err"; exit 1;; \
  esac; done
@echo "test-config: $(6) $(7) pass $(4) and stop $(foreach c,$(3),$(word 1,$(subst =, ,$(c)))=$(word 2,$(subst =, ,$(c))))"
endef

# The base addresses of the host fake register file (tests/bsp/fake/regs.h, used by test_enet,
# test_irq, test_wdog) are hand copies of the BSP regs.h: the same names, the same values.
REGS_BASES = sed -n 's/^$(HASH)define \([A-Za-z0-9_]*_BASE\)[[:space:]][[:space:]]*\(0x[0-9A-Fa-f]*\)u\([^0-9A-Za-z_].*\)*$$/\1 \2/p'
test-config: test-config-bench
	@real=$$($(REGS_BASES) $(BSP_INC)/regs.h | sort); fake=$$($(REGS_BASES) tests/bsp/fake/regs.h | sort); \
	if [ -z "$$real" ] || [ "$$real" != "$$fake" ]; then \
	  echo "test-config: FAIL: the _BASE values of tests/bsp/fake/regs.h differ from $(BSP_INC)/regs.h"; exit 1; fi; \
	echo "test-config: the $$(printf '%s\n' "$$real" | wc -l | tr -d ' ') base addresses of tests/bsp/fake/regs.h equal $(BSP_INC)/regs.h"
	@set -e; for a in $(NO_SPEED_APPS); do \
	  out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=$$a all core-portable misra); \
	  if printf '%s\n' "$$out" | grep -q -- NETIF_A_SPEED; then \
	    echo "test-config: APP=$$a: NETIF_A_SPEED in a build command"; exit 1; fi; done
	@echo "test-config: no NETIF_A_SPEED in the commands of $(NO_SPEED_APPS)"
	@set -e; for a in $(IMAGE_APPS); do \
	  out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=$$a all); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -T $(BSP)/link.ld ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -- ' -T $(BSP)/link.ld ' | grep -c -- ' $(ORPHAN_FLAG) ' || true); \
	  if [ "$$n" -ne 1 ] || [ "$$d" -ne 1 ]; then \
	    echo "test-config: APP=$$a: $$d of $$n link commands with $(ORPHAN_FLAG)"; exit 1; fi; \
	  g=$$(printf '%s\n' "$$out" | grep -- ' -T $(BSP)/link.ld ' | grep -c -- ' $(GUARD_DEFSYM) ' || true); \
	  if [ "$$g" -ne 1 ]; then \
	    echo "test-config: APP=$$a: $$g of $$n link commands with $(GUARD_DEFSYM)"; exit 1; fi; \
	  for f in $(LAYOUT_DEFSYM); do \
	    l=$$(printf '%s\n' "$$out" | grep -- ' -T $(BSP)/link.ld ' | grep -c -- " $$f " || true); \
	    if [ "$$l" -ne 1 ]; then \
	      echo "test-config: APP=$$a: $$l of $$n link commands with $$f"; exit 1; fi; done; \
	  for want in -fstack-usage -Wstack-usage=$(STACK_MAX_FRAME); do what="APP=$$a"; $(CC_FLAG_CHECK); done; done
	@echo "test-config: $(ORPHAN_FLAG), $(GUARD_DEFSYM) and $(LAYOUT_DEFSYM) in the link command, -fstack-usage and -Wstack-usage=$(STACK_MAX_FRAME) in every C compile command of $(IMAGE_APPS)"
	@set -e; tmp=$(BUILD)/test-config/mmu; mkdir -p $$tmp; \
	for c in $(MMU_BAD) $(MMU_GOOD:%=%=GOOD); do \
	  name=$$(echo "$$c" | cut -d= -f1); val=$$(echo "$$c" | cut -d= -f2); \
	  text=$$(echo "$$c" | cut -d= -f3 | tr '~' ' '); \
	  for h in mmu.h board_config.h; do \
	    sed "s/^\(.define $$name[[:space:]]*\)[0-9][0-9A-Fa-fx]*u/\1$$val/" $(BSP_INC)/$$h > $$tmp/$$h; done; \
	  if cmp -s $(BSP_INC)/mmu.h $$tmp/mmu.h && cmp -s $(BSP_INC)/board_config.h $$tmp/board_config.h; \
	  then echo "test-config: mmu.h/board_config.h: $$name not replaced"; exit 1; fi; \
	  if [ "$$text" = GOOD ]; then \
	    if ! err=$$(printf '#include "mmu.h"\n' | $(HOST_CC) -std=c99 -I$$tmp -x c -c - -o /dev/null 2>&1); \
	    then echo "test-config: $$name=$$val refused: $$err"; exit 1; fi; continue; fi; \
	  if err=$$(printf '#include "mmu.h"\n' | $(HOST_CC) -std=c99 -I$$tmp -x c -c - -o /dev/null 2>&1); \
	  then echo "test-config: $$name=$$val accepted"; exit 1; fi; \
	  case "$$err" in *"$$text"*) ;; \
	  *) echo "test-config: $$name=$$val failed without the error '$$text': $$err"; exit 1;; \
	  esac; done; \
	cp $(BSP_INC)/mmu.h $(BSP_INC)/board_config.h $$tmp/; \
	printf '#include "mmu.h"\n' | $(HOST_CC) -std=c99 -I$$tmp -x c -c - -o /dev/null
	@echo "test-config: mmu.h build checks (values of mmu.h and board_config.h) stop the build for: $(foreach c,$(MMU_BAD),$(word 1,$(subst =, ,$(c)))=$(word 2,$(subst =, ,$(c)))); they pass $(MMU_GOOD) and the values of both headers"
	$(call TEST_CONFIG_BOUNDS,storage,bsp/common/board/board_storage.c,$(STORAGE_BAD),$(STORAGE_GOOD),$(PORTABLE_CC) -I$$tmp -Icore/include -Ilib/include -c $$tmp/board_storage.c,board_storage.c,capacity bounds)
	$(call TEST_CONFIG_BOUNDS,slot,,$(SLOT_BAD),$(SLOT_GOOD),$(HOST_CC) -std=c99 -Wall -Wextra -Werror -I$$tmp -I$(BSP_INC) -Ibsp/include -Icore/include -Ilib/include -c $(BSP)/enet/netif_1port_enet_tx_start.c,netif_1port_enet_tx_start.c,body slot check)
	$(call TEST_CONFIG_BOUNDS,console,bsp/common/console/console.c,$(CONSOLE_BAD),$(CONSOLE_GOOD),$(PORTABLE_CC) -I$$tmp -I$(BSP_INC) -Ibsp/include -c $$tmp/console.c,console.c,bounds)
# Product version, in trees of links to this checkout with their own file VERSION: with the version of
# this checkout and then two others the two host tests that compare es_version() and the logo with the
# file pass, and the version is in the compile command of lib/es_version.c and in no other one of
# hello (dry run; a value on the command line has no effect); a changed version then compiles only
# that file again (objects of a dry run faked newer than the stamps); a tree without VERSION and the
# VER_BAD contents stop make.
	@set -e; here=$$(pwd); for t in $(VER_TMP)/tree $(VER_TMP)/none; do mkdir -p $$t; \
	  for f in *; do case $$f in build|VERSION) ;; *) ln -sfn "$$here/$$f" "$$t/$$f";; esac; done; done; \
	t=$(VER_TMP)/tree; mk="$(MAKE) -s --no-print-directory BUILD=build APP=hello -C"; \
	for v in $(ES_VERSION) 12.34.56 7.8.9; do printf '%s\n' $$v > $$t/VERSION; \
	  if ! out=$$($$mk $$t test-run-test_es_version test-run-test_es_logo 2>&1); then \
	    printf '%s\n' "$$out"; echo "test-config: VERSION $$v: host tests failed"; exit 1; fi; \
	  for arg in APP=hello ES_VERSION=9.9.9 ES_VERSION_DEF=-DNONE CFLAGS=-O2; do out=$$($$mk $$t -n -B $$arg all); \
	    n=$$(printf '%s\n' "$$out" | grep -c -- ES_VERSION_TEXT || true); \
	    d=$$(printf '%s\n' "$$out" | grep -F -- " -DES_VERSION_TEXT='\"$$v\"' " | \
	      grep -c -- ' -c lib/es_version\.c -o ' || true); \
	    if [ "$$n" -ne 1 ] || [ "$$d" -ne 1 ]; then \
	      echo "test-config: VERSION $$v, $$arg: $$n commands with ES_VERSION_TEXT, $$d the compile of lib/es_version.c with $$v"; exit 1; fi; \
	  done; done; \
	for o in $$(printf '%s\n' "$$out" | sed -n 's/.* -c [^ ]* -o \([^ ]*\.o\)$$/\1/p'); do \
	  mkdir -p $$t/$$(dirname $$o); touch $$t/$$o; done; \
	touch -t 200001010000 $$t/build/*.stamp; \
	same=$$($$mk $$t -n all | grep -c -- ' -c [^ ]* -o ' || true); echo 1.2.3 > $$t/VERSION; \
	new=$$($$mk $$t -n all | sed -n 's/.* -c \([^ ]*\) -o .*/\1/p'); \
	if [ "$$same" -ne 0 ] || [ "$$new" != lib/es_version.c ]; then \
	  echo "test-config: VERSION: $$same compiles at the same version; compiled after a change:" $$new; exit 1; fi; \
	for b in none $(VER_BAD); do t=$(VER_TMP)/none; \
	  if [ "$$b" != none ]; then t=$(VER_TMP)/tree; printf "$$b" > $$t/VERSION; fi; \
	  if err=$$($$mk $$t -n all 2>&1); then echo "test-config: VERSION '$$b' accepted"; exit 1; fi; \
	  case "$$err" in *"$(VER_ERR)"*) ;; \
	  *) echo "test-config: VERSION '$$b' failed without the error '$(VER_ERR)': $$err"; exit 1;; esac; done
	@echo "test-config: the file VERSION decides es_version(), the logo and one compile command of hello, a change compiles only lib/es_version.c; make stops without the file and for other contents than one line X.Y.Z"

# The cases of the bench switches, the make run time-outs and the stack report command (bench
# images, stack_check.sh and stack_bounds.txt are private): run first by test-config in
# the private tree, one SKIPPED line in the public copy.
ifneq ($(PRIVATE_TREE),)
test-config-bench:
	@set -e; for v in $(ETX_BAD); do \
	  if err=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=enet_tx ENET_TX_SPEED="$$v" all 2>&1 >/dev/null); \
	  then echo "test-config: ENET_TX_SPEED='$$v' accepted"; exit 1; fi; \
	  case "$$err" in *"ENET_TX_SPEED='$$v'"*"$(ETX_ERR)"*) ;; \
	  *) echo "test-config: ENET_TX_SPEED='$$v' failed without the switch error: $$err"; exit 1;; \
	  esac; done
	@set -e; for v in $(ETX_GOOD) default; do \
	  if [ "$$v" = default ]; then w=100; \
	    out=$$(env -u ENET_TX_SPEED MAKEFLAGS= $(MAKE) -s -n BUILD=$(BUILD)/test-config APP=enet_tx all); \
	  else w=$$v; out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=enet_tx ENET_TX_SPEED="$$v" all); fi; \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/enet_tx/.*\.c -o ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -- ' -c apps/enet_tx/.*\.c -o ' | grep -c -- " -DENET_TX_SPEED=$${w}u " || true); \
	  o=$$(printf '%s\n' "$$out" | grep -- ' -c .* -o ' | grep -c -- ENET_TX_SPEED || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ] || [ "$$o" -ne "$$n" ]; then \
	    echo "test-config: ENET_TX_SPEED=$$v: $$d of $$n enet_tx compile commands with -DENET_TX_SPEED=$${w}u, $$o compile commands with ENET_TX_SPEED"; exit 1; fi; done
	@set -e; out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=hello ENET_TX_SPEED=10 all); \
	  if printf '%s\n' "$$out" | grep -q -- ENET_TX_SPEED; then \
	    echo "test-config: APP=hello: ENET_TX_SPEED in a build command"; exit 1; fi
	@set -e; rm -rf $(ETX_TMP); \
	  objs=$$($(MAKE) -s -n BUILD=$(ETX_TMP) APP=enet_tx ENET_TX_SPEED=10 all | sed -n 's/^.* -c .* -o \([^ ]*\.o\)$$/\1/p'); \
	  if [ -z "$$objs" ]; then echo "test-config: ENET_TX_SPEED stamp: no object in the dry run"; exit 1; fi; \
	  touch -t 200001010000 $(ETX_TMP)/*.stamp; \
	  for o in $$objs; do mkdir -p $$(dirname $$o); touch $$o; done; \
	  same=$$($(MAKE) -s -n BUILD=$(ETX_TMP) APP=enet_tx ENET_TX_SPEED=10 all | grep -c -- ' -c .* -o ' || true); \
	  out=$$($(MAKE) -s -n BUILD=$(ETX_TMP) APP=enet_tx ENET_TX_SPEED=100 all); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c .* -o ' || true); \
	  e=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/enet_tx/.*\.c -o ' || true); \
	  w=$$(ls apps/enet_tx/*.c | wc -l); rm -rf $(ETX_TMP); \
	  if [ "$$same" -ne 0 ] || [ "$$n" -ne "$$e" ] || [ "$$e" -ne "$$w" ]; then \
	    echo "test-config: ENET_TX_SPEED stamp: $$same compiles at the same value; after a change $$n compiles, $$e of $$w apps/enet_tx"; exit 1; fi
	@echo "test-config: ENET_TX_SPEED rejected: $(ETX_BAD); accepted and compiled (enet_tx objects only): $(ETX_GOOD); default 100; a change rebuilds only the enet_tx objects"
	@set -e; for v in $(ERF_BAD); do \
	  if err=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=es_tx_run ES_TX_RUN_FAULT="$$v" all 2>&1 >/dev/null); \
	  then echo "test-config: ES_TX_RUN_FAULT='$$v' accepted"; exit 1; fi; \
	  case "$$err" in *"ES_TX_RUN_FAULT='$$v'"*"$(ERF_ERR)"*) ;; \
	  *) echo "test-config: ES_TX_RUN_FAULT='$$v' failed without the switch error: $$err"; exit 1;; \
	  esac; done
	@set -e; for c in $(ERF_GOOD); do v=$${c%%:*}; w=$${c##*:}; \
	  if [ "$$v" = default ]; then \
	    out=$$(env -u ES_TX_RUN_FAULT MAKEFLAGS= $(MAKE) -s -n BUILD=$(BUILD)/test-config APP=es_tx_run all); \
	  else out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=es_tx_run ES_TX_RUN_FAULT="$$v" all); fi; \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/es_tx_run/.*\.c -o ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -- ' -c apps/es_tx_run/.*\.c -o ' | grep -c -- " -DES_TX_RUN_FAULT=$${w}u " || true); \
	  o=$$(printf '%s\n' "$$out" | grep -- ' -c .* -o ' | grep -c -- ES_TX_RUN_FAULT || true); \
	  l=$$(printf '%s\n' "$$out" | grep -- ' -o $(BUILD)/test-config/es_tx_run\.elf' | grep -c -- '$(patsubst %,-Wl$(COMMA)--wrap=%,$(ES_TX_RUN_WRAPS))' || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ] || [ "$$o" -ne "$$n" ] || [ "$$l" -ne 1 ]; then \
	    echo "test-config: ES_TX_RUN_FAULT=$$v: $$d of $$n es_tx_run compile commands with -DES_TX_RUN_FAULT=$${w}u, $$o compile commands with ES_TX_RUN_FAULT, $$l links with the three wraps"; exit 1; fi; done
	@set -e; out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=hello ES_TX_RUN_FAULT=stamp all); \
	  if printf '%s\n' "$$out" | grep -q -e ES_TX_RUN_FAULT -e '--wrap'; then \
	    echo "test-config: APP=hello: ES_TX_RUN_FAULT or --wrap in a build command"; exit 1; fi
	@set -e; rm -rf $(ERF_TMP); \
	  objs=$$($(MAKE) -s -n BUILD=$(ERF_TMP) APP=es_tx_run ES_TX_RUN_FAULT=none all | sed -n 's/^.* -c .* -o \([^ ]*\.o\)$$/\1/p'); \
	  if [ -z "$$objs" ]; then echo "test-config: ES_TX_RUN_FAULT stamp: no object in the dry run"; exit 1; fi; \
	  touch -t 200001010000 $(ERF_TMP)/*.stamp; \
	  for o in $$objs; do mkdir -p $$(dirname $$o); touch $$o; done; \
	  same=$$($(MAKE) -s -n BUILD=$(ERF_TMP) APP=es_tx_run ES_TX_RUN_FAULT=none all | grep -c -- ' -c .* -o ' || true); \
	  out=$$($(MAKE) -s -n BUILD=$(ERF_TMP) APP=es_tx_run ES_TX_RUN_FAULT=stamp all); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c .* -o ' || true); \
	  e=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/es_tx_run/.*\.c -o ' || true); \
	  w=$$(ls apps/es_tx_run/*.c | wc -l); rm -rf $(ERF_TMP); \
	  if [ "$$same" -ne 0 ] || [ "$$n" -ne "$$e" ] || [ "$$e" -ne "$$w" ]; then \
	    echo "test-config: ES_TX_RUN_FAULT stamp: $$same compiles at the same value; after a change $$n compiles, $$e of $$w apps/es_tx_run"; exit 1; fi
	@echo "test-config: ES_TX_RUN_FAULT rejected: $(ERF_BAD); accepted and compiled (es_tx_run objects only): none, stamp, link, phy, first; default none; a change rebuilds only the es_tx_run objects; --wrap of $(ES_TX_RUN_WRAPS) only in the es_tx_run link"
	@set -e; for v in $(WRAP_BAD); do \
	  if err=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=bsp_test BSP_TEST_WRAP="$$v" all 2>&1 >/dev/null); \
	  then echo "test-config: BSP_TEST_WRAP='$$v' accepted"; exit 1; fi; \
	  case "$$err" in *"BSP_TEST_WRAP='$$v'"*"$(WRAP_ERR)"*) ;; \
	  *) echo "test-config: BSP_TEST_WRAP='$$v' failed without the switch error: $$err"; exit 1;; \
	  esac; done
	@set -e; for v in $(WRAP_GOOD); do \
	  out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=bsp_test BSP_TEST_WRAP="$$v" all); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/bsp_test/.*\.c -o ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -- ' -c apps/bsp_test/.*\.c -o ' | grep -c -- "-DBSP_TEST_WRAP=$${v}u " || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ]; then \
	    echo "test-config: BSP_TEST_WRAP=$$v: $$d of $$n bsp_test compile commands with -DBSP_TEST_WRAP=$${v}u"; exit 1; fi; done
	@echo "test-config: BSP_TEST_WRAP rejected: $(WRAP_BAD); accepted and compiled: $(WRAP_GOOD)"
	@set -e; for v in $(END_BAD); do \
	  if err=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=bsp_test BSP_TEST_END="$$v" all 2>&1 >/dev/null); \
	  then echo "test-config: BSP_TEST_END='$$v' accepted"; exit 1; fi; \
	  case "$$err" in *"BSP_TEST_END='$$v'"*"$(END_ERR)"*) ;; \
	  *) echo "test-config: BSP_TEST_END='$$v' failed without the switch error: $$err"; exit 1;; \
	  esac; done
	@set -e; for c in $(END_GOOD); do v=$${c%%:*}; w=$${c##*:}; \
	  if [ "$$v" = default ]; then \
	    out=$$(env -u BSP_TEST_END MAKEFLAGS= $(MAKE) -s -n BUILD=$(BUILD)/test-config APP=bsp_test all); \
	  else out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=bsp_test BSP_TEST_END="$$v" all); fi; \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/bsp_test/.*\.c -o ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -- ' -c apps/bsp_test/.*\.c -o ' | grep -c -- " -DBSP_TEST_END=$${w}u " || true); \
	  o=$$(printf '%s\n' "$$out" | grep -- ' -c .* -o ' | grep -c -- BSP_TEST_END || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ] || [ "$$o" -ne "$$n" ]; then \
	    echo "test-config: BSP_TEST_END=$$v: $$d of $$n bsp_test compile commands with -DBSP_TEST_END=$${w}u, $$o compile commands with BSP_TEST_END"; exit 1; fi; done
	@set -e; out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=hello BSP_TEST_END=wdog all); \
	  if printf '%s\n' "$$out" | grep -q -- BSP_TEST_END; then \
	    echo "test-config: APP=hello: BSP_TEST_END in a build command"; exit 1; fi
	@set -e; rm -rf $(END_TMP); \
	  objs=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=bsp_test BSP_TEST_END=none all | sed -n 's/^.* -c .* -o \([^ ]*\.o\)$$/\1/p'); \
	  if [ -z "$$objs" ]; then echo "test-config: BSP_TEST_END stamp: no object in the dry run"; exit 1; fi; \
	  touch -t 200001010000 $(END_TMP)/*.stamp; \
	  for o in $$objs; do mkdir -p $$(dirname $$o); touch $$o; done; \
	  same=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=bsp_test BSP_TEST_END=none all | grep -c -- ' -c .* -o ' || true); \
	  out=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=bsp_test BSP_TEST_END=wdog all); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- ' -c .* -o ' || true); \
	  e=$$(printf '%s\n' "$$out" | grep -c -- ' -c apps/bsp_test/.*\.c -o ' || true); \
	  w=$$(ls apps/bsp_test/*.c | wc -l); rm -rf $(END_TMP); \
	  if [ "$$same" -ne 0 ] || [ "$$n" -ne "$$e" ] || [ "$$e" -ne "$$w" ]; then \
	    echo "test-config: BSP_TEST_END stamp: $$same compiles at the same value; after a change $$n compiles, $$e of $$w apps/bsp_test"; exit 1; fi
	@echo "test-config: BSP_TEST_END rejected: $(END_BAD); accepted and compiled (bsp_test objects only): $(BSP_TEST_END_TEXT); default none; a change rebuilds only the bsp_test objects"
	@set -e; for c in es_config_check:default:30 hello:default:10 es_config_check:45:45 es_tx_run:default:30; do \
	  a=$${c%%:*}; v=$$(echo $$c | cut -d: -f2); w=$${c##*:}; \
	  if [ "$$v" = default ]; then \
	    out=$$(env -u RUN_TIMEOUT_S MAKEFLAGS= $(MAKE) -s -n BUILD=$(BUILD)/test-config APP=$$a run); \
	  else out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=$$a RUN_TIMEOUT_S=$$v run); fi; \
	  n=$$(printf '%s\n' "$$out" | grep -c -- 'board-run -t ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -c -- "board-run -t $$w " || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ]; then \
	    echo "test-config: APP=$$a RUN_TIMEOUT_S=$$v: $$d of $$n board-run commands with -t $$w"; exit 1; fi; done
	@echo "test-config: make run time-out: es_config_check and es_tx_run 30 s, other images 10 s, RUN_TIMEOUT_S given wins"
	@set -e; for c in STACK_GUARD_PAGE_BYTES=:not~one~value STACK_FRAME_MARGIN=:not~one~value STACK_BOUNDS=:not~one~value \
	    STACK_FRAME_MARGIN=72~8:not~one~value STACK_FRAME_MARGIN=abc:not~a~number STACK_GUARD_PAGE_BYTES=0x:not~a~number \
	    STACK_FRAME_MARGIN=0xffffffffffffffff:not~a~number \
	    STACK_FRAME_MARGIN=$(MMU_PAGE_BYTES):not~a~number~above STACK_FRAME_MARGIN=5000:not~a~number~above; do \
	  v=$$(echo "$${c%%:*}" | tr '~' ' '); w=$$(echo "$${c##*:}" | tr '~' ' '); \
	  if out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config APP=hello "$$v" all 2>&1); then \
	    echo "test-config: build value of the board '$$v' accepted"; exit 1; fi; \
	  if ! printf '%s\n' "$$out" | grep -q -- "$(BSP)/target.mk: .*$$w"; then \
	    echo "test-config: build value of the board '$$v': another error than '$$w':"; printf '%s\n' "$$out"; exit 1; fi; done
	@echo "test-config: $(BSP)/target.mk: a missing, double or malformed value and a frame limit not above 0 stop make"
	@set -e; rm -rf $(END_TMP); \
	  objs=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=hello all | sed -n 's/^.* -c .*\.[cS] -o \([^ ]*\.o\)$$/\1/p'); \
	  if [ -z "$$objs" ]; then echo "test-config: config.stamp: no object in the dry run"; exit 1; fi; \
	  touch -t 200001010000 $(END_TMP)/*.stamp; \
	  for o in $$objs; do mkdir -p $$(dirname $$o); touch $$o; done; \
	  out=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=hello all); \
	  same=$$(printf '%s\n' "$$out" | grep -c -- ' -c .*\.[cS] -o ' || true); \
	  w=$$(printf '%s\n' "$$objs" | wc -l); \
	  if [ "$$same" -ne 0 ]; then echo "test-config: config.stamp: $$same compiles with the same board values"; exit 1; fi; \
	  for v in STACK_FRAME_MARGIN=104 "ARCH=$(ARCH) -mthumb" "BSP_SRC=$(sort $(BSP_SRC))"; do \
	    out=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=hello all); touch -t 200001010000 $(END_TMP)/*.stamp; \
	    out=$$($(MAKE) -s -n BUILD=$(END_TMP) APP=hello "$$v" all); \
	    n=$$(printf '%s\n' "$$out" | grep -c -- ' -c .*\.[cS] -o ' || true); \
	    if [ "$$n" -ne "$$w" ]; then \
	      echo "test-config: config.stamp: after a change to '$$v' $$n of $$w compiles"; exit 1; fi; done; rm -rf $(END_TMP)
	@echo "test-config: another frame margin, other code generation flags and another order of BSP_SRC compile every C and assembly object again"
	@set -e; for c in none MMU_PAGE_BYTES=0x2000 STACK_GUARD_PAGE_BYTES=0x2000 STACK_FRAME_MARGIN=104 STACK_BOUNDS=other.txt; do \
	  page=$(STACK_GUARD_PAGE_BYTES); margin=$(STACK_FRAME_MARGIN); bounds=$(STACK_BOUNDS); set -- "$$c"; \
	  case $$c in none) set --;; *PAGE_BYTES=*) page=$${c#*=};; *MARGIN=*) margin=$${c#*=};; *) bounds=$${c#*=};; esac; \
	  out=$$($(MAKE) -s -n BUILD=$(BUILD)/test-config "$$@" stack-check); \
	  want=$$(($$page - $$margin)); \
	  n=$$(printf '%s\n' "$$out" | grep -c -- 'tools/check/stack_check/stack_check.sh ' || true); \
	  d=$$(printf '%s\n' "$$out" | grep -cF -- "tools/check/stack_check/stack_check.sh $(NM) $$want $$bounds " || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ]; then \
	    echo "test-config: board value $$c: $$d of $$n stack report commands with the limit $$want and $$bounds"; exit 1; fi; \
	  cc=$$($(MAKE) -s -n -B BUILD=$(BUILD)/test-config APP=hello "$$@" all); \
	  n=$$(printf '%s\n' "$$cc" | grep -c -- ' -c [^ ]*\.c -o ' || true); \
	  d=$$(printf '%s\n' "$$cc" | grep -- ' -c [^ ]*\.c -o ' | grep -c -- " -Wstack-usage=$$want " || true); \
	  if [ "$$n" -eq 0 ] || [ "$$n" -ne "$$d" ]; then \
	    echo "test-config: board value $$c: $$d of $$n C compiles of hello with -Wstack-usage=$$want"; exit 1; fi; \
	  for i in $(IMAGE_APPS) $(IMAGE_VARIANT_DIRS); do \
	    case " $$(printf '%s ' $$out) " in *" $(BUILD)/test-config/check/$$i "*) ;; \
	    *) echo "test-config: stack report command without the image dir $$i"; exit 1;; esac; done; \
	done; test -f $(STACK_BOUNDS)
	@echo "test-config: every C compile has -Wstack-usage=MMU_PAGE_BYTES - $(STACK_FRAME_MARGIN) ($(STACK_MAX_FRAME); page 0x2000 gives $$((0x2000 - $(STACK_FRAME_MARGIN))), margin 104 gives $$(($(MMU_PAGE_BYTES) - 104))), the stack report command that limit and the list of the board ($(STACK_BOUNDS)), and names every image-check dir"
else
test-config-bench:
	$(call PUBLIC_SKIP,bench images and their switches$(COMMA) stack report tools)
endif

# MISRA C:2012 checks with the cppcheck addon (rule texts are not shipped: IDs only).
CPPCHECK      ?= cppcheck
CPPCHECK_ARGS := --std=c99 --platform=unix32 --addon=misra --inline-suppr \
                 --enable=warning,style,performance,portability \
                 --suppressions-list=misra-suppressions.txt \
                 --error-exitcode=1 --quiet -I$(BSP_INC) -Ibsp/include -Icore/include -Ilib/include \
                 $(ES_VERSION_DEF)

# Each bench app has its own main(): one cppcheck run per app (MISRA 8.6 across apps otherwise).
# misra_check.sh fails a run on a non-zero exit status or on any printed line: cppcheck 2.13
# leaves the exit status 0 for whole-program addon findings (rules 2.5, 5.9, 8.6, ...).
MISRA_APPS    := $(wildcard apps/*)

# BSP_TEST_DEFS only for the apps/bsp_test run, ENET_TX_DEFS only for the apps/enet_tx run,
# ES_TX_RUN_DEFS only for the apps/es_tx_run run (the bench switches are not seen by the other
# runs). One target per app (misra-<app>), in the order of MISRA_APPS in a serial make (stops at the
# first app with a finding); the summary line after all of them.
MISRA_RUNS := $(MISRA_APPS:apps/%=misra-%)
.PHONY: $(MISRA_RUNS)
$(MISRA_RUNS): misra-%:
	@set -e; for a in apps/$*; do \
	  echo "== misra $$a"; \
	  case $$a in apps/bsp_test) defs="$(BSP_TEST_DEFS)";; apps/enet_tx) defs="$(ENET_TX_DEFS)";; \
	  apps/es_tx_run) defs="$(ES_TX_RUN_DEFS)";; \
	  *) defs="";; esac; \
	  case " $(APPS_OWN_ENTRIES) " in *" $$(basename $$a) "*) core="$(CORE_NOENTRY_SRC)";; \
	  *) core="$(CORE_ALL_SRC)";; esac; \
	  sh tools/check/misra_check/misra_check.sh $(CPPCHECK) $(CPPCHECK_ARGS) $$defs bsp $$core lib $$a; \
	done

misra: $(MISRA_RUNS)
	@echo "misra: $(words $(MISRA_APPS)) run(s), no finding"

# core/ must be hardware independent: every core/*.c compiles with the host compiler in strict C99,
# with only core/include and lib/include on the include path and no definition from the build; no
# asm/attribute/pragma.
# lib/ under the same rules, with only lib/include on the include path (it uses neither core/ nor
# bsp/); the one definition from the build is the version for lib/es_version.c.
# Every core/include/*.h and lib/include/*.h is also compiled alone (one translation unit holding
# only its #include), so an interface header is checked as strict, self-contained C99 before
# anything includes it.
# Include whitelist (include_check.py): every #include of a core/ file names a header of
# core/include, lib/include or core/ itself (the internal header of a module in part files,
# es_config_priv.h), of a lib/ file a header of lib/include, or <stdint.h>, <stdbool.h>, <stddef.h>
# (no other system header, no path).
CORE_SRC := $(shell find core -name '*.c' 2>/dev/null)
CORE_HDR := $(sort $(wildcard core/include/*.h))
LIB_SRC  := $(shell find lib -name '*.c' 2>/dev/null)
LIB_HDR  := $(sort $(wildcard lib/include/*.h))
CORE_HDR_ALL := $(shell find core -name '*.h' 2>/dev/null)
LIB_HDR_ALL  := $(shell find lib -name '*.h' 2>/dev/null)
PORTABLE_CC := $(HOST_CC) -std=c99 -pedantic-errors -Wall -Wextra -Werror

CORE_FORBIDDEN := __asm__|__asm|\<asm\>|__attribute__|\#[[:space:]]*pragma

core-portable:
	@for d in core lib; do if [ -d $$d ] && grep -rnE '$(CORE_FORBIDDEN)' $$d; then \
	  echo "core-portable: forbidden construct in $$d/ (asm, attribute or pragma)"; exit 1; fi; done
	@$(PY) tools/check/include_check/include_check.py --dir core/include --dir lib/include --dir core \
	  $(CORE_SRC) $(CORE_HDR_ALL)
	@$(PY) tools/check/include_check/include_check.py --dir lib/include $(LIB_SRC) $(LIB_HDR_ALL)
	@set -e; for f in $(CORE_SRC); do \
	  echo "== $$f"; \
	  $(PORTABLE_CC) -Icore/include -Ilib/include -c $$f -o /dev/null; \
	done; echo "core-portable: $(words $(CORE_SRC)) core file(s) ok"
	@set -e; for h in $(CORE_HDR); do \
	  echo "== $$h"; \
	  printf '#include "%s"\n' "$$(basename $$h)" | \
	    $(PORTABLE_CC) -Icore/include -Ilib/include -x c -c - -o /dev/null; \
	done; echo "core-portable: $(words $(CORE_HDR)) core header(s) ok"
	@set -e; for f in $(LIB_SRC); do \
	  echo "== $$f"; \
	  case $$f in lib/es_version.c) set -- $(ES_VERSION_DEF);; *) set --;; esac; \
	  $(PORTABLE_CC) -Ilib/include "$$@" -c $$f -o /dev/null; \
	done; echo "core-portable: $(words $(LIB_SRC)) lib file(s) ok"
	@set -e; for h in $(LIB_HDR); do \
	  echo "== $$h"; \
	  printf '#include "%s"\n' "$$(basename $$h)" | \
	    $(PORTABLE_CC) -Ilib/include -x c -c - -o /dev/null; \
	done; echo "core-portable: $(words $(LIB_HDR)) lib header(s) ok"

# Place of every C, header, assembly and linker script file of core/, bsp/ and lib/ and of every
# file of tools/: source_layout.sh, first its fixture cases (test_source_layout.sh).
source-layout:
	@sh tools/check/source_layout/test_source_layout.sh
	@sh tools/check/source_layout/source_layout.sh

# Limits of the coding rules, per function definition at most cyclomatic complexity 10, length 60
# lines and 5 parameters (in apps/ the parameters only) and a file comment of at most 20 lines, over
# every .c, .h and .S file of core/, bsp/, lib/ and apps/ and the linker scripts of the boards (file
# comment only): code_limits.sh, the file comment by file_comment_check.awk, the functions by lizard
# of the Python aids (PYAIDS, a pinned version) with an empty whitelist; first the fixture cases of
# tests/limits/ (test_code_limits.sh). Without lizard the part on the functions prints SKIPPED, a
# failure with TRACE_REQUIRED=1 (as py-lint).
LIMITS_SRC := $(sort $(shell find core bsp lib apps -name '*.[chS]' 2>/dev/null) $(wildcard bsp/*/link.ld))
LIZARD_WHITELIST = $(BUILD)/code-limits/whitelizard-empty.txt

code-limits:
	@mkdir -p $(dir $(LIZARD_WHITELIST)) && : > $(LIZARD_WHITELIST)
	@liz='$(PYAIDS)/bin/lizard'; if [ ! -x "$$liz" ]; then \
	  if [ "$(TRACE_REQUIRED)" = 1 ]; then echo "code-limits: FAILED (TRACE_REQUIRED=1, no lizard at $(PYAIDS))"; exit 1; fi; \
	  echo "code-limits: function limits SKIPPED (no lizard at $(PYAIDS))"; liz=-; fi; \
	sh tools/check/code_limits/test_code_limits.sh "$$liz" $(LIZARD_WHITELIST) && \
	sh tools/check/code_limits/code_limits.sh "$$liz" $(LIZARD_WHITELIST) $(LIMITS_SRC)

# Checks on the target images and objects, always on a clean build ($(BUILD)/check deleted first:
# objects depend on the configuration stamp only, not on CFLAGS): every app of apps/ with the
# default configuration and bench switches (each removed from the environment and MAKEFLAGS
# cleared, like the default cases of test-config), in its own build dir $(BUILD)/check/<app>/;
# then the other values of the bench switches (IMAGE_VARIANTS: bsp_test quick run and terminal cases
# with BSP_TEST_WRAP=0, enet_tx at 10 Mb/s, es_tx_run with the fault switch stamp, link, phy and
# first), each in $(BUILD)/check/<app>.<variant>/ (map and nm listing named after that dir), stack
# report and runtime routine check as for the default images.
# - Stack usage and frame limit: stack-check, one run of stack_check.sh over all images, writes the
#   flat report $(BUILD)/check/<dir>.stack.txt of each image from the .su files of -fstack-usage
#   (every function with its frame, largest first) and the bounds of stack_bounds.txt for the
#   functions without .su data found by the map and nm of the image (startup.S only; no library
#   member is linked); a dynamic frame, a C object without .su, a frame or bound above
#   STACK_MAX_FRAME, a function without an entry or an entry in no image fails.
# - Runtime routines: no compiler runtime routine (libgcc) in any image; no link passes -lgcc
#   (-nostdlib), so a call to one fails the link (runtime-fixture-check: a 64-bit division links to
#   the undefined __aeabi_uldivmod); runtime_map_check.sh: no map of any image has an "Archive
#   member included" section (the fixture link with an archive member must fail it).
# - Register access (LLR-BSP-090..093): tests/target/regs_probe.c compiled with the airborne CFLAGS;
#   objdump_ref_check.sh: the listing of each probe function section must equal the reviewed
#   reference regs_reference.txt (one load or store of the accessor's width at [r0], then bx lr).
#   Fixtures that must fail: the probe at -O0, and tests/target/regs_probe_tail.S (a data word after
#   a probe's .size in its section).
# - CRC-32 object code (LLR-CFG-012): the section of es_crc32 in the image object of core/es_crc32.c
#   in es_config_check (CRC_OBJ, the object linked into es_config_check.elf, no separate compile)
#   must equal the reviewed reference crc_reference.txt line by line (one byte loop, 8 bit steps
#   without a data-dependent branch). Fixture that must fail: tests/target/crc_if_form.c, the bit
#   step written with an if, compiled without -fno-optimize-crc (GCC's own CRC form). A compiler or
#   flag change that changes the code fails; the new reference is a reviewed change (renewal in the
#   reference header: `sh tools/check/objdump_ref_check/objdump_ref_check.sh <objdump> - <object>
#   <symbol>` prints the listing).
# - Orphan sections (LLR-BSP-128): every image above links with --orphan-handling=error;
#   orphan-check links the hello objects with the stray-section fixture
#   tests/target/orphan_section.S (section .orphan_test, outside every pattern of link.ld) and
#   passes only when that link fails with the linker's orphan error naming .orphan_test.
# - Configuration region checks: cfg-link-check links the hello objects with __mmu_cfg_base and with
#   __mmu_cfg_size each one section (MMU_SECTION_BYTES) above the mmu.h value and passes only when
#   each link fails with the ASSERT text of its check alone, and the link with the mmu.h values
#   passes.
# - RX DMA region checks (LLR-BSP-225): rxdma-link-check, the same with __mmu_rxdma_base and
#   __mmu_rxdma_size each one section above the values of mmu.h.
# - Core memory region checks (LLR-BSP-238): core-link-check, the same with __mmu_core_base and
#   __mmu_core_size each one section above the values of mmu.h; and the storage of core/
#   (LLR-BSP-237): empty in the link of the image, forced by -u board_storage wholly in the region,
#   not in .bss and not in the .bin, and a region of 1 MB too small for it stops the link.
# - TX pool checks (LLR-BSP-231): txpool-link-check, the same with __mmu_tx_pool_base one byte
#   above MMU_TX_POOL_BASE, with __mmu_tx_pool_offset 0 and __mmu_tx_pool_base MMU_DMA_BASE (the
#   pool moved into .dma), and with __tx_pool_bytes reaching one byte past the DMA region.
# - Page layout and guard slot checks (LLR-BSP-210, 211, 121): layout-link-check, the same with
#   __mmu_image_section_base one section higher, __mmu_page_bytes twice MMU_PAGE_BYTES,
#   __mmu_section_bytes twice MMU_SECTION_BYTES, __mmu_layout_words MMU_LAYOUT_WORDS + 1 and
#   __bsp_stack_guard_bytes twice BSP_STACK_GUARD_BYTES.
IMAGE_APPS  := $(notdir $(sort $(wildcard apps/*)))
# <app>.<variant>/<switches> (switches comma separated). Together with the default images every
# conditional part of the bench sources is compiled once.
IMAGE_VARIANTS := bsp_test.quick/BSP_TEST_WRAP=0 bsp_test.wdog/BSP_TEST_WRAP=0,BSP_TEST_END=wdog \
                  bsp_test.abort/BSP_TEST_WRAP=0,BSP_TEST_END=abort \
                  bsp_test.reentry/BSP_TEST_WRAP=0,BSP_TEST_END=reentry \
                  bsp_test.idle/BSP_TEST_WRAP=0,BSP_TEST_END=idle \
                  bsp_test.guard/BSP_TEST_WRAP=0,BSP_TEST_END=guard \
                  bsp_test.gpage/BSP_TEST_WRAP=0,BSP_TEST_END=gpage \
                  bsp_test.xn/BSP_TEST_WRAP=0,BSP_TEST_END=xn \
                  bsp_test.astack/BSP_TEST_WRAP=0,BSP_TEST_END=astack \
                  bsp_test.resetinfo/BSP_TEST_WRAP=0,BSP_TEST_END=resetinfo \
                  enet_tx.speed10/ENET_TX_SPEED=10 \
                  es_tx_run.stamp/ES_TX_RUN_FAULT=stamp es_tx_run.link/ES_TX_RUN_FAULT=link \
                  es_tx_run.phy/ES_TX_RUN_FAULT=phy es_tx_run.first/ES_TX_RUN_FAULT=first
IMAGE_VARIANT_DIRS := $(foreach v,$(IMAGE_VARIANTS),$(firstword $(subst /, ,$(v))))
IMAGE_UNSET := -u CONFIG -u APP -u BUILD -u BSP_TEST_WRAP -u BSP_TEST_END -u ENET_TX_SPEED \
               -u ES_TX_RUN_FAULT
NM          := $(CROSS)nm
AR          := $(CROSS)ar
OBJDUMP     := $(CROSS)objdump
PROBE_DIR   := $(BUILD)/check/probe
REGS_PROBES := probe_reg_read probe_reg_write probe_reg_write16 probe_reg_read16
# $(call must_differ,<label>,<object>,<reference>,<symbols>,<text>): objdump_ref_check.sh must
# fail on the fixture object with <text> in its output.
must_differ = if sh tools/check/objdump_ref_check/objdump_ref_check.sh $(OBJDUMP) $(3) $(2) $(4) > $(2).log 2>&1; then \
  echo "$(1): FAIL: the fixture passed"; exit 1; fi; \
  grep -q -F -- '$(5)' $(2).log || { cat $(2).log; echo "$(1): FAIL: the fixture failed without '$(5)'"; exit 1; }; \
  echo "$(1): the fixture differs: $$(grep -m1 -F -- '$(5)' $(2).log)"
CRC_OBJ     := $(BUILD)/check/es_config_check/core/es_crc32.c.o

# image-check, stack-check and orphan-check run in the private tree only (PRIVATE_TREE).
ifneq ($(PRIVATE_TREE),)
# The steps of image-check as targets: the clean step, one build per app and variant
# (image-build-<dir>: build, map copy of a variant, nm listing), then the post checks after all
# builds, in this order in a serial make.
IMAGE_BUILDS := $(addprefix image-build-,$(IMAGE_APPS) $(IMAGE_VARIANT_DIRS))
IMAGE_POSTS  := image-check-stack image-check-runtime image-check-regs image-check-crc \
                image-check-orphan image-check-cfg image-check-rxdma image-check-core \
                image-check-txpool image-check-layout
.PHONY: image-check-clean $(IMAGE_BUILDS) $(IMAGE_POSTS)
image-check-clean:
	rm -rf $(BUILD)/check

$(IMAGE_BUILDS): image-build-%: image-check-clean
	@set -e; for v in $(or $(filter $*/%,$(IMAGE_VARIANTS)),$*); do \
	  d=$$(echo "$$v" | cut -d/ -f1); a=$$(echo "$$d" | cut -d. -f1); \
	  sw=$$(echo "$$v" | cut -s -d/ -f2 | tr ',' ' '); \
	  echo "== image-check $$a$${sw:+ $$sw}"; \
	  env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/$$d APP=$$a $$sw all; \
	  if [ "$$d" != "$$a" ]; then cp $(BUILD)/check/$$d/$$a.map $(BUILD)/check/$$d/$$d.map; fi; \
	  $(NM) $(BUILD)/check/$$d/$$a.elf > $(BUILD)/check/$$d/$$d.nm; \
	done

$(IMAGE_POSTS): $(IMAGE_BUILDS)
image-check-stack:
	@$(MAKE) --no-print-directory stack-check
	@$(MAKE) --no-print-directory stack-fixture-check
image-check-runtime:
	sh tools/check/runtime_map_check/runtime_map_check.sh $(foreach d,$(IMAGE_APPS) $(IMAGE_VARIANT_DIRS),$(BUILD)/check/$(d)/$(d).map)
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  RUNTIME_DIR=$(BUILD)/check/runtime runtime-fixture-check
image-check-regs:
	@mkdir -p $(PROBE_DIR)
	$(CC) $(CFLAGS) -c tests/target/regs_probe.c -o $(PROBE_DIR)/regs_probe.c.o
	sh tools/check/objdump_ref_check/objdump_ref_check.sh $(OBJDUMP) tools/check/objdump_ref_check/regs_reference.txt $(PROBE_DIR)/regs_probe.c.o $(REGS_PROBES)
	$(CC) $(CFLAGS) -O0 -c tests/target/regs_probe.c -o $(PROBE_DIR)/regs_probe_O0.c.o
	@$(call must_differ,regs-check -O0,$(PROBE_DIR)/regs_probe_O0.c.o,tools/check/objdump_ref_check/regs_reference.txt,$(REGS_PROBES),FAIL objdump-ref)
	$(CC) $(ASFLAGS) -c tests/target/regs_probe_tail.S -o $(PROBE_DIR)/regs_probe_tail.S.o
	@$(call must_differ,regs-check tail,$(PROBE_DIR)/regs_probe_tail.S.o,tools/check/objdump_ref_check/regs_reference.txt,$(REGS_PROBES),+.word 0xe12fff1e)
image-check-crc:
	@mkdir -p $(PROBE_DIR)
	sh tools/check/objdump_ref_check/objdump_ref_check.sh $(OBJDUMP) tools/check/objdump_ref_check/crc_reference.txt $(CRC_OBJ) es_crc32
	$(CC) $(filter-out -fno-optimize-crc,$(CFLAGS)) -c tests/target/crc_if_form.c -o $(PROBE_DIR)/crc_if_form.c.o
	$(CC) $(CFLAGS) -c tests/target/crc_if_form.c -o $(PROBE_DIR)/crc_if_loop.c.o
	@sh tools/check/objdump_ref_check/objdump_ref_check.sh $(OBJDUMP) - $(PROBE_DIR)/crc_if_form.c.o es_crc32 > $(PROBE_DIR)/crc_if_form.txt
	@sh tools/check/objdump_ref_check/objdump_ref_check.sh $(OBJDUMP) - $(PROBE_DIR)/crc_if_loop.c.o es_crc32 > $(PROBE_DIR)/crc_if_loop.txt
	@if grep -q sbfx $(PROBE_DIR)/crc_if_form.txt || ! grep -q sbfx $(PROBE_DIR)/crc_if_loop.txt; then \
	  echo "crc-check if-form: FAIL: GCC's CRC form not seen (the fixture would not prove it)"; exit 1; fi; \
	echo "crc-check if-form: GCC's CRC form without -fno-optimize-crc ($$(grep -vc '^<' $(PROBE_DIR)/crc_if_form.txt) lines, no sbfx bit step)"
	@$(call must_differ,crc-check if-form,$(PROBE_DIR)/crc_if_form.c.o,tools/check/objdump_ref_check/crc_reference.txt,es_crc32,FAIL objdump-ref)
image-check-orphan:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  ORPHAN_DIR=$(BUILD)/check/orphan orphan-check
image-check-cfg:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  CFG_LINK_DIR=$(BUILD)/check/cfg-link cfg-link-check
image-check-rxdma:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  RXDMA_LINK_DIR=$(BUILD)/check/rxdma-link rxdma-link-check
image-check-core:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  CORE_LINK_DIR=$(BUILD)/check/core-link core-link-check
image-check-txpool:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  TXPOOL_LINK_DIR=$(BUILD)/check/txpool-link txpool-link-check
image-check-layout:
	env $(IMAGE_UNSET) MAKEFLAGS= $(MAKE) -s BUILD=$(BUILD)/check/hello APP=hello \
	  LAYOUT_LINK_DIR=$(BUILD)/check/layout-link layout-link-check

image-check: $(IMAGE_POSTS)

# Stack report of image-check (above, after its builds): every image dir of $(BUILD)/check; then the
# fixture cases: the two fixture sources compiled with the image CFLAGS must stop with GCC's
# -Wstack-usage error, and test_stack_check.sh runs the script on changed copies of the hello dir.
STACK_DIRS = $(addprefix $(BUILD)/check/,$(IMAGE_APPS) $(IMAGE_VARIANT_DIRS))
STACK_FIX_DIR := $(BUILD)/check/stack-fix
stack-check:
	sh tools/check/stack_check/stack_check.sh $(NM) $(STACK_MAX_FRAME) $(STACK_BOUNDS) $(STACK_DIRS)
stack-fixture-check:
	@rm -rf $(STACK_FIX_DIR); mkdir -p $(STACK_FIX_DIR)
	@set -e; for c in "big:stack usage is " "vla:stack usage might be unbounded"; do \
	  f=$${c%%:*}; want=$${c#*:}; extra=; [ "$$f" = vla ] && extra=-Wno-vla; \
	  if $(CC) $(CFLAGS) $$extra -c tests/target/stack_$$f.c -o $(STACK_FIX_DIR)/$$f.o \
	    > $(STACK_FIX_DIR)/$$f.log 2>&1; then echo "stack-check: FAIL: stack_$$f.c compiled"; exit 1; fi; \
	  grep -q -F -- "$$want" $(STACK_FIX_DIR)/$$f.log || { cat $(STACK_FIX_DIR)/$$f.log; \
	    echo "stack-check: FAIL: stack_$$f.c stopped without '$$want'"; exit 1; }; \
	  echo "stack-check: stack_$$f.c stops: $$(grep -F -- "$$want" $(STACK_FIX_DIR)/$$f.log | sed 's/^.*error: //')"; done
	sh tools/check/stack_check/test_stack_check.sh $(NM) $(OBJCOPY) $(STACK_MAX_FRAME) $(STACK_BOUNDS) $(BUILD)/check/hello \
	  $(STACK_FIX_DIR)/case

# Runtime routine fixture links of image-check (above): the objects of the image APP (already built
# there) with the image link flags, map and log in RUNTIME_DIR. A 64-bit division
# (tests/target/runtime_div.c) must stop the link with the undefined __aeabi_uldivmod; a link with a
# fixture archive member (tests/target/runtime_member.c) passes, and runtime_map_check.sh must fail
# on its map.
RUNTIME_DIR ?= $(BUILD)/runtime
RUNTIME_MSG := undefined reference to .__aeabi_uldivmod.
runtime-fixture-check: $(APP_OBJ)
	@mkdir -p $(RUNTIME_DIR)
	$(CC) $(CFLAGS) -c tests/target/runtime_div.c -o $(RUNTIME_DIR)/runtime_div.c.o
	$(CC) $(CFLAGS) -c tests/target/runtime_member.c -o $(RUNTIME_DIR)/runtime_member.c.o
	$(AR) rcs $(RUNTIME_DIR)/libfixture.a $(RUNTIME_DIR)/runtime_member.c.o
	@if $(CC) $(LDFLAGS_LINK) -Wl,-Map=$(RUNTIME_DIR)/div.map $(APP_OBJ) $(RUNTIME_DIR)/runtime_div.c.o \
	  -Wl,--require-defined=runtime_div -o $(RUNTIME_DIR)/div.elf >$(RUNTIME_DIR)/div.log 2>&1; \
	then echo "runtime-check: FAIL: the link with a 64-bit division passed"; exit 1; fi; \
	if ! grep -q -E "$(RUNTIME_MSG)" $(RUNTIME_DIR)/div.log; then cat $(RUNTIME_DIR)/div.log; \
	  echo "runtime-check: FAIL: the link failed without the undefined __aeabi_uldivmod"; exit 1; fi; \
	echo "runtime-check: the link with a 64-bit division stops: $$(grep -m1 -E "$(RUNTIME_MSG)" $(RUNTIME_DIR)/div.log | sed 's/^.*: //')"
	@$(CC) $(LDFLAGS_LINK) -Wl,-Map=$(RUNTIME_DIR)/member.map $(APP_OBJ) $(RUNTIME_DIR)/libfixture.a \
	  -Wl,--require-defined=runtime_member -o $(RUNTIME_DIR)/member.elf
	@if sh tools/check/runtime_map_check/runtime_map_check.sh $(RUNTIME_DIR)/member.map >$(RUNTIME_DIR)/member.log 2>&1; \
	then echo "runtime-check: FAIL: the map with an archive member passed"; exit 1; fi; \
	grep -q 'libfixture.a(runtime_member.c.o)' $(RUNTIME_DIR)/member.log || { cat $(RUNTIME_DIR)/member.log; \
	  echo "runtime-check: FAIL: the map check failed without naming the member"; exit 1; }; \
	echo "runtime-check: the map with an archive member fails: $$(grep -m1 'libfixture.a(' $(RUNTIME_DIR)/member.log | sed 's/^ *//')"

# Stray-section link of image-check (above): the objects of the image APP (already built there)
# with the fixture object, the image link flags (map output in ORPHAN_DIR, not over the image map)
# and --require-defined, so that --gc-sections keeps the fixture section. Run through image-check.
ORPHAN_DIR ?= $(BUILD)/orphan
# The linker's error text: orphan section `.orphan_test' from `<object>' (quotes matched by '.').
ORPHAN_MSG := orphan section .[.]orphan_test. from
orphan-check: $(APP_OBJ)
	@mkdir -p $(ORPHAN_DIR)
	$(CC) $(ASFLAGS) -c tests/target/orphan_section.S -o $(ORPHAN_DIR)/orphan_section.S.o
	@if $(CC) $(LDFLAGS_LINK) -Wl,-Map=$(ORPHAN_DIR)/orphan.map $(APP_OBJ) $(ORPHAN_DIR)/orphan_section.S.o \
	  -Wl,--require-defined=orphan_test_word -o $(ORPHAN_DIR)/orphan.elf >$(ORPHAN_DIR)/link.log 2>&1; \
	then echo "orphan-check: FAIL: the link with section .orphan_test passed"; exit 1; fi; \
	if ! grep -q -E "$(ORPHAN_MSG)" $(ORPHAN_DIR)/link.log; then cat $(ORPHAN_DIR)/link.log; \
	  echo "orphan-check: FAIL: the link failed without the orphan error of .orphan_test"; exit 1; fi; \
	echo "orphan-check: the link with section .orphan_test stops: $$(grep -E "$(ORPHAN_MSG)" $(ORPHAN_DIR)/link.log | sed 's/^.*error: //')"
else
# Public copy: the object code checks, their tools and fixtures (tools/, tests/target/) and the
# bench images are private.
image-check stack-check stack-fixture-check runtime-fixture-check orphan-check:
	$(call PUBLIC_SKIP,object code check tools and bench images)
endif

# Negative links of the link-time checks of link.ld (image-check, above): the objects of the image
# APP (already built there) with the image link flags, one --defsym value of the Makefile changed,
# map, ELF and log in the case dir (not over the image map). A case passes only when its link fails
# and the log holds the ASSERT text of its check and no other line but the linker's exit status
# line (the check alone); the link with the values of the headers passes.
# $(call link_with,DIR,CASE,FLAGS): the image link with the link flags FLAGS.
link_with = $(CC) $(3) -Wl,-Map=$(1)/$(2).map $(APP_OBJ) -o $(1)/$(2).elf >$(1)/$(2).log 2>&1
# $(call neg_link,DIR,CASE,SYMBOL,VALUE,BAD): the image link with --defsym SYMBOL=BAD in place of
# SYMBOL=VALUE.
neg_link = $(call link_with,$(1),$(2),$(subst -Wl$(COMMA)--defsym=$(3)=$(4) ,-Wl$(COMMA)--defsym=$(3)=$(5) ,$(LDFLAGS_LINK) ))
LD_STATUS_MSG := collect2: error: ld returned 1 exit status
# $(call neg_link_case,TARGET,DIR,CASE,SYMBOL,VALUE,BAD,MSG): one negative case (recipe line).
neg_link_case = @if $(call neg_link,$(2),$(3),$(4),$(5),$(6)); then \
	  echo "$(1): FAIL: the link with $(4)=$(6) passed"; exit 1; fi; \
	if ! grep -q -F '$(7)' $(2)/$(3).log || grep -v -F -e '$(7)' -e '$(LD_STATUS_MSG)' $(2)/$(3).log | grep -q .; then \
	  cat $(2)/$(3).log; \
	  echo "$(1): FAIL: the link with $(4)=$(6) failed without the text '$(7)' alone"; exit 1; fi; \
	echo "$(1): the link with $(4)=$(6) stops: $$(grep -F '$(7)' $(2)/$(3).log | sed 's/^.*ld: //')"
# $(call neg_link2_case,TARGET,DIR,CASE,SYM1,VALUE1,BAD1,SYM2,VALUE2,BAD2,MSG): one negative case
# with two --defsym values changed (recipe line; the same pass rule as neg_link_case).
neg_link2 = $(call link_with,$(1),$(2),$(subst -Wl$(COMMA)--defsym=$(6)=$(7) ,-Wl$(COMMA)--defsym=$(6)=$(8) ,$(subst -Wl$(COMMA)--defsym=$(3)=$(4) ,-Wl$(COMMA)--defsym=$(3)=$(5) ,$(LDFLAGS_LINK) )))
neg_link2_case = @if $(call neg_link2,$(2),$(3),$(4),$(5),$(6),$(7),$(8),$(9)); then \
	  echo "$(1): FAIL: the link with $(4)=$(6) and $(7)=$(9) passed"; exit 1; fi; \
	if ! grep -q -F '$(10)' $(2)/$(3).log || grep -v -F -e '$(10)' -e '$(LD_STATUS_MSG)' $(2)/$(3).log | grep -q .; then \
	  cat $(2)/$(3).log; \
	  echo "$(1): FAIL: the link with $(4)=$(6) and $(7)=$(9) failed without the text '$(10)' alone"; exit 1; fi; \
	echo "$(1): the link with $(4)=$(6) and $(7)=$(9) stops: $$(grep -F '$(10)' $(2)/$(3).log | sed 's/^.*ld: //')"
# $(call neg_link_real,TARGET,DIR,VALUES): the unchanged link passes (recipe line).
neg_link_real = @if ! $(call link_with,$(2),real,$(LDFLAGS_LINK)); then \
	  cat $(2)/real.log; echo "$(1): FAIL: the link with the values $(3) failed"; exit 1; fi; \
	echo "$(1): the link with the values $(3) passes"
plus_section = $(shell printf '0x%08X' $$(($(1) + $(MMU_SECTION_BYTES))))

# Configuration region: __mmu_cfg_base and __mmu_cfg_size each one section higher.
CFG_LINK_DIR ?= $(BUILD)/cfg-link
CFG_BASE_MSG := link.ld: CFG region origin differs from MMU_CFG_BASE
CFG_SIZE_MSG := link.ld: CFG region length differs from MMU_CFG_SIZE
cfg-link-check: $(APP_OBJ)
	@mkdir -p $(CFG_LINK_DIR)
	$(call neg_link_real,cfg-link-check,$(CFG_LINK_DIR),of mmu.h $(MMU_CFG_BASE) $(MMU_CFG_SIZE))
	$(call neg_link_case,cfg-link-check,$(CFG_LINK_DIR),base,__mmu_cfg_base,$(MMU_CFG_BASE),$(call plus_section,$(MMU_CFG_BASE)),$(CFG_BASE_MSG))
	$(call neg_link_case,cfg-link-check,$(CFG_LINK_DIR),size,__mmu_cfg_size,$(MMU_CFG_SIZE),$(call plus_section,$(MMU_CFG_SIZE)),$(CFG_SIZE_MSG))

# RX DMA region (LLR-BSP-225): __mmu_rxdma_base and __mmu_rxdma_size each one section higher.
RXDMA_LINK_DIR ?= $(BUILD)/rxdma-link
RXDMA_BASE_MSG := link.ld: RXDMA region origin differs from MMU_RXDMA_BASE
RXDMA_SIZE_MSG := link.ld: RXDMA region length differs from MMU_RXDMA_SIZE
rxdma-link-check: $(APP_OBJ)
	@mkdir -p $(RXDMA_LINK_DIR)
	$(call neg_link_real,rxdma-link-check,$(RXDMA_LINK_DIR),of mmu.h $(MMU_RXDMA_BASE) $(MMU_RXDMA_SIZE))
	$(call neg_link_case,rxdma-link-check,$(RXDMA_LINK_DIR),base,__mmu_rxdma_base,$(MMU_RXDMA_BASE),$(call plus_section,$(MMU_RXDMA_BASE)),$(RXDMA_BASE_MSG))
	$(call neg_link_case,rxdma-link-check,$(RXDMA_LINK_DIR),size,__mmu_rxdma_size,$(MMU_RXDMA_SIZE),$(call plus_section,$(MMU_RXDMA_SIZE)),$(RXDMA_SIZE_MSG))

# Core memory region (LLR-BSP-237, 238): __mmu_core_base and __mmu_core_size each one section
# higher. Storage of core/ (board_storage.c): its output section is empty in the link of an image
# that does not call board_storage() (all but CORE_STORAGE_APPS, which call es_config_init(): there
# it is as in the next link); with -u board_storage it starts at MMU_CORE_BASE and ends inside the
# region, .bss keeps its size and the .bin grows by code and constants only; a copy of link.ld with
# the region cut to 1 MB (__mmu_core_size too) stops with the ASSERT text, beside it only the
# linker's own lines on the full region.
CORE_LINK_DIR ?= $(BUILD)/core-link
CORE_STORAGE_APPS := es_config_check es_tx_run tx_example
CORE_SMALL_MSG := link.ld: the storage of core/ ends above the CORE region
CORE_SMALL_LD := will not fit in region .CORE.|region .CORE. overflowed by
CORE_SMALL_BYTES := 0x00100000
CORE_FORCE := -Wl$(COMMA)-u$(COMMA)board_storage
CORE_SMALL_FLAGS = $(subst $(BSP)/link.ld,$(CORE_LINK_DIR)/small.ld,$(subst \
  __mmu_core_size=$(MMU_CORE_SIZE),__mmu_core_size=$(CORE_SMALL_BYTES),$(LDFLAGS_LINK))) $(CORE_FORCE)
# $(call elf_sym,ELF,SYMBOL): shell text, the address of SYMBOL as a number.
elf_sym = $$((0x$$($(NM) $(1) | sed -n 's/^\([0-9a-f]*\) . $(2)$$/\1/p')))
CORE_BASE_MSG := link.ld: CORE region origin differs from MMU_CORE_BASE
CORE_SIZE_MSG := link.ld: CORE region length differs from MMU_CORE_SIZE
core-link-check: $(APP_OBJ)
	@mkdir -p $(CORE_LINK_DIR)
	$(call neg_link_real,core-link-check,$(CORE_LINK_DIR),of mmu.h $(MMU_CORE_BASE) $(MMU_CORE_SIZE))
	$(call neg_link_case,core-link-check,$(CORE_LINK_DIR),base,__mmu_core_base,$(MMU_CORE_BASE),$(call plus_section,$(MMU_CORE_BASE)),$(CORE_BASE_MSG))
	$(call neg_link_case,core-link-check,$(CORE_LINK_DIR),size,__mmu_core_size,$(MMU_CORE_SIZE),$(call plus_section,$(MMU_CORE_SIZE)),$(CORE_SIZE_MSG))
	@if ! $(call link_with,$(CORE_LINK_DIR),storage,$(LDFLAGS_LINK) $(CORE_FORCE)); then \
	  cat $(CORE_LINK_DIR)/storage.log; \
	  echo "core-link-check: FAIL: the link with board_storage failed"; exit 1; fi
	@$(OBJCOPY) -O binary $(CORE_LINK_DIR)/real.elf $(CORE_LINK_DIR)/real.bin
	@$(OBJCOPY) -O binary $(CORE_LINK_DIR)/storage.elf $(CORE_LINK_DIR)/storage.bin
	@e0=$(call elf_sym,$(CORE_LINK_DIR)/real.elf,__core_bss_start); \
	e1=$(call elf_sym,$(CORE_LINK_DIR)/real.elf,__core_bss_end); \
	s0=$(call elf_sym,$(CORE_LINK_DIR)/storage.elf,__core_bss_start); \
	s1=$(call elf_sym,$(CORE_LINK_DIR)/storage.elf,__core_bss_end); \
	b0=$$(($(call elf_sym,$(CORE_LINK_DIR)/real.elf,__bss_end) - $(call elf_sym,$(CORE_LINK_DIR)/real.elf,__bss_start))); \
	b1=$$(($(call elf_sym,$(CORE_LINK_DIR)/storage.elf,__bss_end) - $(call elf_sym,$(CORE_LINK_DIR)/storage.elf,__bss_start))); \
	n0=$$(wc -c < $(CORE_LINK_DIR)/real.bin); n1=$$(wc -c < $(CORE_LINK_DIR)/storage.bin); \
	echo "core-link-check: storage of core/: image $$((e1 - e0)) bytes, forced $$((s1 - s0)) bytes in CORE; .bss $$b0 and $$b1, .bin $$n0 and $$n1 bytes"; \
	if [ $$e0 -ne $$(($(MMU_CORE_BASE))) ] || [ $$e1 -ne $(if $(filter $(CORE_STORAGE_APPS),$(APP)),$$s1,$$e0) ] || [ $$s0 -ne $$e0 ] \
	  || [ $$s1 -le $$s0 ] || [ $$s1 -gt $$(($(MMU_CORE_BASE) + $(MMU_CORE_SIZE))) ] \
	  || [ $$b0 -ne $$b1 ] || [ $$n1 -gt $$((n0 + 2 * $(MMU_PAGE_BYTES))) ]; then \
	  echo "core-link-check: FAIL: the storage of core/ is not placed in the CORE region alone"; exit 1; fi
	@sed 's/^\( *CORE (rw) : ORIGIN = 0x[0-9A-F]*, LENGTH = \)4M$$/\11M/' $(BSP)/link.ld > $(CORE_LINK_DIR)/small.ld
	@if cmp -s $(BSP)/link.ld $(CORE_LINK_DIR)/small.ld; then \
	  echo "core-link-check: FAIL: CORE length of link.ld not replaced"; exit 1; fi
	@if $(call link_with,$(CORE_LINK_DIR),small,$(CORE_SMALL_FLAGS)); then \
	  echo "core-link-check: FAIL: the link with a CORE region of 1 MB passed"; exit 1; fi; \
	if ! grep -q -F '$(CORE_SMALL_MSG)' $(CORE_LINK_DIR)/small.log \
	  || grep -v -E -e '$(CORE_SMALL_MSG)' -e '$(CORE_SMALL_LD)' -e '$(LD_STATUS_MSG)' $(CORE_LINK_DIR)/small.log | grep -q .; then \
	  cat $(CORE_LINK_DIR)/small.log; \
	  echo "core-link-check: FAIL: the link with a CORE region of 1 MB failed without the region text alone"; exit 1; fi; \
	echo "core-link-check: the link with a CORE region of 1 MB stops: $$(grep -F '$(CORE_SMALL_MSG)' $(CORE_LINK_DIR)/small.log | sed 's/^.*ld: //')"

# TX pool (LLR-BSP-231): __mmu_tx_pool_base one byte higher; the pool moved into .dma (offset 0,
# base MMU_DMA_BASE: two symbols changed, neg_link2); __tx_pool_bytes one byte past the region.
TXPOOL_LINK_DIR ?= $(BUILD)/txpool-link
TXPOOL_BASE_MSG := link.ld: mmu_tx_pool differs from MMU_TX_POOL_BASE
TXPOOL_DMA_MSG := link.ld: .dma ends above mmu_tx_pool
TXPOOL_END_MSG := link.ld: TX pool ends above the DMA region
TXPOOL_BAD_BASE := $(shell printf '0x%08X' $$(($(MMU_TX_POOL_BASE) + 1)))
TXPOOL_BAD_BYTES := $(shell printf '0x%08X' $$(($(MMU_DMA_SIZE) - $(MMU_TX_POOL_OFFSET) + 1)))
txpool-link-check: $(APP_OBJ)
	@mkdir -p $(TXPOOL_LINK_DIR)
	$(call neg_link_real,txpool-link-check,$(TXPOOL_LINK_DIR),of mmu.h $(MMU_TX_POOL_OFFSET) $(MMU_TX_POOL_BASE) $(TX_POOL_BYTES))
	$(call neg_link_case,txpool-link-check,$(TXPOOL_LINK_DIR),base,__mmu_tx_pool_base,$(MMU_TX_POOL_BASE),$(TXPOOL_BAD_BASE),$(TXPOOL_BASE_MSG))
	$(call neg_link2_case,txpool-link-check,$(TXPOOL_LINK_DIR),dma,__mmu_tx_pool_offset,$(MMU_TX_POOL_OFFSET),0x00000000,__mmu_tx_pool_base,$(MMU_TX_POOL_BASE),$(MMU_DMA_BASE),$(TXPOOL_DMA_MSG))
	$(call neg_link_case,txpool-link-check,$(TXPOOL_LINK_DIR),bytes,__tx_pool_bytes,$(TX_POOL_BYTES),$(TXPOOL_BAD_BYTES),$(TXPOOL_END_MSG))

# Page layout and guard slot: __mmu_image_section_base one section higher, __mmu_page_bytes twice
# the page, __mmu_section_bytes twice the section, __mmu_layout_words one word more,
# __bsp_stack_guard_bytes twice the slot.
LAYOUT_LINK_DIR ?= $(BUILD)/layout-link
SECTION_BASE_MSG := link.ld: DDR region origin differs from MMU_IMAGE_SECTION_BASE
PAGE_BYTES_MSG := link.ld: PAGE_BYTES differs from MMU_PAGE_BYTES
SECTION_BYTES_MSG := link.ld: IMAGE_SECTION_BYTES differs from MMU_SECTION_BYTES
LAYOUT_WORDS_MSG := link.ld: mmu_image_layout word count differs from MMU_LAYOUT_WORDS
GUARD_BYTES_MSG := link.ld: STACK_GUARD_BYTES differs from bsp_stack.h BSP_STACK_GUARD_BYTES
layout-link-check: $(APP_OBJ)
	@mkdir -p $(LAYOUT_LINK_DIR)
	$(call neg_link_real,layout-link-check,$(LAYOUT_LINK_DIR),of mmu.h and bsp_stack.h)
	$(call neg_link_case,layout-link-check,$(LAYOUT_LINK_DIR),base,__mmu_image_section_base,$(MMU_IMAGE_SECTION_BASE),$(call plus_section,$(MMU_IMAGE_SECTION_BASE)),$(SECTION_BASE_MSG))
	$(call neg_link_case,layout-link-check,$(LAYOUT_LINK_DIR),page,__mmu_page_bytes,$(MMU_PAGE_BYTES),$(shell printf '0x%08X' $$(($(MMU_PAGE_BYTES) * 2))),$(PAGE_BYTES_MSG))
	$(call neg_link_case,layout-link-check,$(LAYOUT_LINK_DIR),section,__mmu_section_bytes,$(MMU_SECTION_BYTES),$(shell printf '0x%08X' $$(($(MMU_SECTION_BYTES) * 2))),$(SECTION_BYTES_MSG))
	$(call neg_link_case,layout-link-check,$(LAYOUT_LINK_DIR),words,__mmu_layout_words,$(MMU_LAYOUT_WORDS),$(shell echo $$(($(MMU_LAYOUT_WORDS) + 1))),$(LAYOUT_WORDS_MSG))
	$(call neg_link_case,layout-link-check,$(LAYOUT_LINK_DIR),guard,__bsp_stack_guard_bytes,$(STACK_GUARD_BYTES),$(shell echo $$(($(STACK_GUARD_BYTES) * 2))),$(GUARD_BYTES_MSG))

# The parts of check, run by one recursive make with -j$(CHECK_JOBS) (default 1: one after another
# in the listed order, stop at the first failing part, also under an inherited -j: the serial way
# for debugging; the number of cores of the host for a fast check), each part a recursive make of
# its own (check-part-<part>); above 1 with --output-sync=recurse where make has it, so the output
# of a part is printed together when the part ends. trace, public-check, core-portable and
# source-layout (every file of bsp/common/) walk or grep the source dirs, where cppcheck of misra
# writes its temporary .dump and .ctu-info files: they start after misra, as in the serial order.
# The inner steps of test, test-tools, misra and image-check are make targets: parallel under the
# jobserver, in their listed order in a serial make. check together with one of its parts on the
# command line is refused (the part would run twice), FILES= too (it would narrow py-lint).
CHECK_PARTS := test test-tools test-config misra core-portable source-layout code-limits py-lint \
               sh-lint trace public-check code-cover image-check
CHECK_JOBS  ?= 1
CHECK_OSYNC := $(if $(filter-out 1,$(CHECK_JOBS)),$(if $(filter output-sync,$(.FEATURES)),--output-sync=recurse))
CHECK_PART_TARGETS := $(addprefix check-part-,$(CHECK_PARTS))
.PHONY: $(CHECK_PART_TARGETS)
ifneq ($(filter check,$(MAKECMDGOALS)),)
ifneq ($(filter $(CHECK_PARTS) $(CHECK_PART_TARGETS),$(MAKECMDGOALS)),)
$(error check runs $(filter $(CHECK_PARTS) $(CHECK_PART_TARGETS),$(MAKECMDGOALS)) itself: name check alone)
endif
ifneq ($(FILES),)
$(error check lints every Python file: no FILES= with check)
endif
endif
check:
	+@$(MAKE) --no-print-directory -j$(CHECK_JOBS) $(CHECK_OSYNC) $(CHECK_PART_TARGETS)
$(CHECK_PART_TARGETS): check-part-%:
	+@$(MAKE) --no-print-directory $*
check-part-trace check-part-public-check check-part-core-portable check-part-source-layout: check-part-misra

clean:
	rm -rf $(BUILD)
