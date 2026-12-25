# SPDX-License-Identifier: GPL-3.0-or-later
# loki/hyp/Makefile - build the minimal EL2 Loki hyp (`loki_hyp` subpartition).
#
# Output: $(BUILD_DIR)/loki_hyp.bin, linked at RKP_NS 0xD0200000,
# max 128 KiB. Loaded by the stock-LK stub only on the Android path.
SHELL := /bin/bash
CROSS_COMPILE ?= aarch64-none-linux-gnu-
BUILD_DIR ?= build
CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
ASFLAGS := -fno-pie -fno-pic -mgeneral-regs-only -mstrict-align \
	-ffreestanding -nostdlib -nostartfiles -Wall -Werror \
	-march=armv8-a -mcpu=generic -I.
BUDGET := 131072

.PHONY: all clean
all: $(BUILD_DIR)/loki_hyp.bin

$(BUILD_DIR)/hyp_entry.o: hyp_entry.S hyp_config.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/loki_hyp.elf: $(BUILD_DIR)/hyp_entry.o hyp.ld
	$(LD) -T hyp.ld -o $@ $(BUILD_DIR)/hyp_entry.o

$(BUILD_DIR)/loki_hyp.bin: $(BUILD_DIR)/loki_hyp.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c%s $@); \
	if [ $$size -gt $(BUDGET) ]; then \
		echo "FATAL: loki_hyp.bin is $$size bytes, over the $(BUDGET) B budget." >&2; \
		exit 1; \
	fi; \
	echo "loki_hyp.bin: $$size bytes (budget $(BUDGET))"

clean:
	rm -rf $(BUILD_DIR)
