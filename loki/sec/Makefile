# loki/sec/Makefile — Build the EL3 BL31 Stage-1 hook and the bl2_ext cave patcher.
#
# Three outputs:
#   $(BUILD_DIR)/loki-sec-hook.bin  — Stage-1 BL31 hook blob (2 KiB budget).
#   $(BUILD_DIR)/bl2_ext_cave.bin   — bl2_ext patcher embedding loki-sec-hook.bin (5888 B budget).
#   $(BUILD_DIR)/el3_ext.bin        — Stage-2 EL3 extension packed as `loki_sec` subpartition.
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
LOKI_UNIV_TAP ?= 0
# hook at 0x66c0 is a BL to 0x436c4; cave at 0x16800, 5888 bytes).
BL2_CAVE_BASE := 0x16800
BL2_CAVE_SIZE := 5888
BL2_STOCK_TARGET := 0x436c4

CC := $(CROSS_COMPILE)gcc
LD := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy

CFLAGS := -Os -fno-pie -fno-pic -fomit-frame-pointer -mgeneral-regs-only -mstrict-align \
	-ffreestanding -nostdlib -nostartfiles -Wall -Werror \
	-march=armv8-a+crc -mcpu=generic \
	-I. -Itargets/$(TARGET)
ASFLAGS := -fno-pie -fno-pic -mgeneral-regs-only -mstrict-align \
	-ffreestanding -nostdlib -nostartfiles -Wall -Werror \
	-march=armv8-a+crc -mcpu=generic \
	-I. -Itargets/$(TARGET)

ifeq ($(LOKI_UNIV_TAP),1)
CFLAGS += -DLOKI_EL3_UNIV_SMC_TAP=1
ASFLAGS += -DLOKI_EL3_UNIV_SMC_TAP=1
endif

OBJS := $(BUILD_DIR)/bl31_hook.o $(BUILD_DIR)/bl31_hook_asm.o
EXT_OBJS := $(BUILD_DIR)/el3_ext.o $(BUILD_DIR)/sec_main.o
EXT_BUDGET := 262144

ifeq ($(LOKI_SEC),0)
all:
	@echo "loki/sec: LOKI_SEC=0, sec disabled, skipping EL3 hook build"
else
all: $(BUILD_DIR)/loki-sec-hook.bin $(BUILD_DIR)/bl2_ext_cave.bin $(BUILD_DIR)/el3_ext.bin
endif

$(BUILD_DIR)/bl31_hook.o: bl31_hook.c el3_abi.h sec_internal.h targets/$(TARGET)/target_config.h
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

$(BUILD_DIR)/el3_ext.o: el3_ext.S el3_abi.h targets/$(TARGET)/target_config.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/sec_main.o: sec_main.c el3_abi.h sec_internal.h targets/$(TARGET)/target_config.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/el3_ext.elf: $(EXT_OBJS) sec.ld
	$(LD) -T sec.ld -o $@ $(EXT_OBJS)

$(BUILD_DIR)/el3_ext.bin: $(BUILD_DIR)/el3_ext.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c%s $@); \
	if [ $$size -gt $(EXT_BUDGET) ]; then \
		echo "FATAL: el3_ext.bin is $$size bytes, over the $(EXT_BUDGET) B budget." >&2; \
		exit 1; \
	fi; \
	echo "el3_ext.bin: $$size bytes (budget $(EXT_BUDGET))"

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
