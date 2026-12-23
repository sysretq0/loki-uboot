# SPDX-License-Identifier: GPL-3.0-or-later
# loki/stub/Makefile — Build the loader stub, ported from
# original Loki payload/stage1/Makefile and loki-bootloader
# payload/loki/Makefile.
#
# The stub is a tiny bare-metal binary, linked at the cave
# address 0xFFFF000050F1F240, 27,552 bytes max, 0-byte
# .data/.bss. It compiles loki/entry.c, config.c, keypad.c,
# uart.c in, so loki_entry() runs in the stub, not in U-Boot.
#
# Usage: make -C loki/stub, or ./scripts/build.sh, which
# builds it after U-Boot. Output: build/loki-stub.bin
SHELL := /bin/bash
ROOT ?= ../..
BUILD_DIR ?= $(ROOT)/build
CROSS_COMPILE ?= aarch64-none-linux-gnu-

CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy

# Flags, compared with loki-bootloader payload/loki and payload/sec:
#   -ffreestanding -fno-builtin -fno-pie -fno-pic -O2: same as
#     early Loki. Space is not a constraint, the cave is 27,552
#     bytes and the stub is a few KB, so -O2, not -Os.
#   -mgeneral-regs-only -mstrict-align: same, no FP/SIMD, no
#     unaligned access. Without -mgeneral-regs-only the compiler
#     can emit FP/SIMD the LK context does not save, and without
#     -mstrict-align it can emit unaligned loads that fault.
#   -fno-stack-protector -fno-common: from loki-bootloader.
#     Without them the compiler can emit __stack_chk_fail calls
#     and COMMON symbols that do not exist in the cave.
#   -fno-jump-tables -fomit-frame-pointer: from loki-bootloader
#     sec, no jump tables in RX cave, no frame pointer.
#   No -mcpu: generic armv8-a, so the same stub code ports to
#     another Cortex-A core. -mcpu=cortex-a76 would emit A76
#     instructions that brick on a different core.
#   No -fpie, ever: PIE uses a GOT, it will not run at the
#     cave address. That is the flag that bricks.
CFLAGS := -nostdlib -ffreestanding -fno-builtin -fno-pie -fno-pic -O2 \
	  -fno-stack-protector -fno-common -fno-jump-tables -fomit-frame-pointer \
	  -fno-unwind-tables -fno-asynchronous-unwind-tables \
	  -Wall -Wextra -Werror -mgeneral-regs-only -mstrict-align \
	  -ffunction-sections -fdata-sections \
	  -I. -I../include -I../boards/aarch64/advan_x1
CFLAGS += $(EXTRA_CFLAGS)

SRCS_C := stub.c storage.c ../entry.c ../config.c ../keypad.c ../uart.c
SRCS_S := entry.S
OBJS := $(patsubst %.c,$(BUILD_DIR)/stub/%.o,$(SRCS_C)) \
	$(patsubst %.S,$(BUILD_DIR)/stub/%.o,$(SRCS_S))

.PHONY: all clean
all: $(BUILD_DIR)/loki-stub.bin

$(BUILD_DIR)/stub/%.o: %.c stub.h ../boards/aarch64/advan_x1/board.h ../include/entry.h ../include/config.h ../include/keypad.h ../include/uart.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/stub/%.o: %.S stub.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -D__ASSEMBLY__ -c $< -o $@

$(BUILD_DIR)/loki-stub.elf: $(OBJS) stub.ld
	$(LD) -T stub.ld --gc-sections -z max-page-size=4096 -o $@ $(OBJS)

$(BUILD_DIR)/loki-stub.bin: $(BUILD_DIR)/loki-stub.elf
	$(OBJCOPY) -O binary $< $@
	@sz=$$(wc -c < $@); echo "loki-stub: $$sz / 27552 bytes"

clean:
	rm -rf $(BUILD_DIR)/stub $(BUILD_DIR)/loki-stub.bin $(BUILD_DIR)/loki-stub.elf
