# loki/sec/Makefile — Build the EL3 BL31 Stage-1 hook.
#
# The hook is a freestanding blob, linked at 0x48220800 (BL31 RX tail).
# It must fit in the 2 KiB budget (LOKI_EL3_BL31_HOOK_BUDGET).
#
# Usage:
#   make -C loki/sec CROSS_COMPILE=aarch64-none-linux-gnu- BUILD_DIR=build
#
# Output: $(BUILD_DIR)/loki-sec-hook.bin
#
# Flags are brick-critical, same as the stub: -fno-pie -fno-pic,
# -mgeneral-regs-only, -mstrict-align. The hook runs at EL3 in BL31,
# so it must not use floating point, SIMD, or PIC.

CROSS_COMPILE ?= aarch64-none-linux-gnu-
BUILD_DIR ?= build
TARGET ?= mt6789

CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy

CFLAGS := -O2 -fno-pie -fno-pic -mgeneral-regs-only -mstrict-align \
	-ffreestanding -nostdlib -nostartfiles -Wall -Werror \
	-march=armv8-a -mcpu=generic \
	-I. -Itargets/$(TARGET)

ASFLAGS := -fno-pie -fno-pic -mgeneral-regs-only -mstrict-align \
	-ffreestanding -nostdlib -nostartfiles -Wall -Werror \
	-march=armv8-a -mcpu=generic \
	-I. -Itargets/$(TARGET)

OBJS := $(BUILD_DIR)/bl31_hook.o $(BUILD_DIR)/bl31_hook_asm.o

all: $(BUILD_DIR)/loki-sec-hook.bin

$(BUILD_DIR)/bl31_hook.o: bl31_hook.c el3_abi.h targets/$(TARGET)/target_config.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/bl31_hook_asm.o: bl31_hook.S el3_abi.h targets/$(TARGET)/target_config.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/loki-sec-hook.elf: $(OBJS) bl31_hook.ld
	$(LD) -T bl31_hook.ld -o $@ $(OBJS)

$(BUILD_DIR)/loki-sec-hook.bin: $(BUILD_DIR)/loki-sec-hook.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c%s $@); \
	if [ $$size -gt 2048 ]; then \
		echo "FATAL: loki-sec-hook.bin is $$size bytes, over the 2 KiB budget." >&2; \
		exit 1; \
	fi; \
	echo "loki-sec-hook.bin: $$size bytes (budget 2048)"

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
