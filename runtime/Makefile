# SPDX-License-Identifier: GPL-3.0-or-later
# Build the static C++ `loki` runtime CLI (sec only) for the Loki
# U-Boot fork.
#
# Usage:
#   make                # host build -> build/bin/host/loki
#   make ARCH=host      # same as above
#   make ARCH=aarch64   # needs aarch64-linux-gnu-g++ in PATH
#
# The binary is static, so it runs on the phone's mainline Linux
# and on Android (no dynamic loader dependency).

ARCH          ?= host
BUILD_ROOT    ?= build/bin
STRIP_BIN     ?= 1
STATIC        ?= 1

CXX_HOST      ?= g++
CXX_AARCH64   ?= aarch64-linux-gnu-g++

COMMON_CXXFLAGS := -std=c++17 -Os -Wall -Wextra -Werror \
                   -D_FILE_OFFSET_BITS=64 \
                   -fno-exceptions -fno-rtti \
                   -ffunction-sections -fdata-sections \
                   -Iinclude -I../loki/sec

COMMON_LDFLAGS  := -Wl,--gc-sections
ifeq ($(STRIP_BIN),1)
COMMON_LDFLAGS  += -s
endif
ifeq ($(STATIC),1)
COMMON_LDFLAGS  += -static
endif

.PHONY: all host aarch64 clean

ifeq ($(ARCH),host)
CXX           := $(CXX_HOST)
else ifeq ($(ARCH),aarch64)
CXX           := $(CXX_AARCH64)
else
$(error Unsupported ARCH '$(ARCH)' (expected host or aarch64))
endif

OUT_DIR := $(BUILD_ROOT)/$(ARCH)
OBJ_DIR := $(OUT_DIR)/.obj
BIN     := $(OUT_DIR)/loki
SRCS    := src/main.cpp src/common.cpp src/sec.cpp src/smc_names.cpp
OBJS    := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(SRCS))
HEADERS := include/loki_rt/common.hpp include/loki_rt/sec.hpp \
           include/loki_rt/smc_names.hpp \
           ../loki/sec/el3_abi.h

all: $(BIN)

$(OBJ_DIR)/%.o: src/%.cpp $(HEADERS)
	@mkdir -p $(OBJ_DIR)
	$(CXX) $(COMMON_CXXFLAGS) -c $< -o $@

$(BIN): $(OBJS)
	@mkdir -p $(OUT_DIR)
	$(CXX) $^ $(COMMON_LDFLAGS) -o $@
	@echo "[+] Built $(ARCH) static binary: $@ ($$(wc -c < $@) bytes)"

host:
	@$(MAKE) --no-print-directory ARCH=host all

aarch64:
	@$(MAKE) --no-print-directory ARCH=aarch64 all

clean:
	rm -rf $(BUILD_ROOT)
