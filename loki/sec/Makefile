# loki/sec/Makefile — Build the EL3 BL31 Stage-1 hook and the bl2_ext cave patcher.
#
# Two outputs:
#   $(BUILD_DIR)/loki-sec-hook.bin  — the BL31 hook blob (2 KiB budget).
#   $(BUILD_DIR)/bl2_ext_cave.bin  — the bl2_ext hook, with the BL31 hook
#     blob embedded, injected into a dead-code cave in bl2_ext (5888 B budget).
#     bl2_ext runs it when it loads BL31, and it patches BL31 in memory.
#
# Usage:
#   make -C loki/sec CROSS_COMPILE=aarch64-none-linux-gnu- BUILD_DIR=build
#
# Flags are brick-critical, same as the stub: -fno-pie -fno-pic,
# -mgeneral-regs-only, -mstrict-align. The hook runs at EL3 in BL31,
# so it must not use floating point, SIMD, or PIC.

CROSS_COMPILE ?= aarch64-none-linux-gnu-
BUILD_DIR ?= build
TARGET ?= mt6789

# Compile-time gate: sec is only built when LOKI_SEC=1.
# build.sh sets this from CONFIG_LOKI_SEC in the U-Boot .config.
# LOKI_SEC=0 skips the hook and the patcher entirely, so no sec
# code is produced. Default 1, so a direct `make` here still
# builds the hook, as before.
LOKI_SEC ?= 1
# hook at 0x66c0 is a BL to 0x436c4; cave at 0x16800, 5888 bytes).
BL2_CAVE_BASE := 0x16800
BL2_CAVE_SIZE := 5888
BL2_STOCK_TARGET := 0x436c4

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

ifeq ($(LOKI_SEC),0)
all:
	@echo "loki/sec: LOKI_SEC=0, sec disabled, skipping EL3 hook build"
else
all: $(BUILD_DIR)/loki-sec-hook.bin $(BUILD_DIR)/bl2_ext_cave.bin
endif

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

$(BUILD_DIR)/bl2_ext_hook.o: bl2_ext_hook.S el3_abi.h targets/$(TARGET)/target_config.h $(BUILD_DIR)/loki-sec-hook.bin
	@mkdir -p $(BUILD_DIR)
	$(CC) $(ASFLAGS) -DBL31_HOOK_BIN_PATH=\"$(abspath $(BUILD_DIR)/loki-sec-hook.bin)\" -c $< -o $@

$(BUILD_DIR)/bl2_ext_cave.elf: $(BUILD_DIR)/bl2_ext_hook.o bl2_ext_hook.ld
	$(LD) -T bl2_ext_hook.ld --gc-sections \
		--defsym LOKI_CAVE_BASE=$(BL2_CAVE_BASE) \
		--defsym LOKI_CAVE_SIZE=$(BL2_CAVE_SIZE) \
		--defsym LOKI_CAVE_STOCK_TARGET=$(BL2_STOCK_TARGET) \
		-o $@ $(BUILD_DIR)/bl2_ext_hook.o

$(BUILD_DIR)/bl2_ext_cave.bin: $(BUILD_DIR)/bl2_ext_cave.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c%s $@); \
	if [ $$size -gt $(BL2_CAVE_SIZE) ]; then \
		echo "FATAL: bl2_ext_cave.bin is $$size bytes, over the $(BL2_CAVE_SIZE) B budget." >&2; \
		exit 1; \
	fi; \
	echo "bl2_ext_cave.bin: $$size bytes (budget $(BL2_CAVE_SIZE))"

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
