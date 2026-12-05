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

CFLAGS := -nostdlib -ffreestanding -fno-builtin -fno-pie -fno-pic -Os \
	  -fno-unwind-tables -fno-asynchronous-unwind-tables \
	  -Wall -Wextra -Werror -mgeneral-regs-only -mstrict-align \
	  -ffunction-sections -fdata-sections \
	  -I. -I../include -I../boards/aarch64/advan_x1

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
	$(LD) -T stub.ld --gc-sections -o $@ $(OBJS)

$(BUILD_DIR)/loki-stub.bin: $(BUILD_DIR)/loki-stub.elf
	$(OBJCOPY) -O binary $< $@
	@sz=$$(wc -c < $@); echo "loki-stub: $$sz / 27552 bytes"

clean:
	rm -rf $(BUILD_DIR)/stub $(BUILD_DIR)/loki-stub.bin $(BUILD_DIR)/loki-stub.elf
