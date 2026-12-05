#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Setup the toolchain for Loki-U-Boot, once per machine.
# Run: ./scripts/setup-toolchain.sh
#
# What it does, in order:
#   1. Host tools, via apt (Ubuntu 24.04, x86_64 host):
#      bison, flex, bc, device-tree-compiler, swig, python3, make, gcc.
#      This machine had no apt sources at all, so this script adds
#      the Ubuntu noble sources first, then apt update, then install.
#      /etc and apt-installed packages are ephemeral in this VM.
#      If they disappear after a VM replacement, re-run this script.
#   2. Cross compiler, in the workspace, so it persists:
#      ARM GNU toolchain 13.2.rel1, aarch64-none-linux-gnu,
#      into ~/workspace/toolchains/arm-gnu-toolchain-13.2.rel1-x86_64-aarch64-none-linux-gnu/
#      Downloaded from developer.arm.com, ~250 MB, verified by
#      running aarch64-none-linux-gnu-gcc --version.
#      loki-bootloader uses CROSS_COMPILE=aarch64-linux-gnu-.
#      This toolchain's binaries are aarch64-none-linux-gnu-,
#      so scripts/build.sh uses that prefix when it finds it
#      in the workspace, otherwise it falls back to
#      aarch64-linux-gnu- from PATH / apt.
#   3. Check: aarch64 gcc, bison, flex, bc, dtc all present.
#
# It does not build anything. It does not touch the repo.
# Re-running it is safe: apt install is idempotent, the
# toolchain download is skipped if the directory already exists.
set -euo pipefail

TOOLCHAIN_ROOT="$HOME/workspace/toolchains"
TOOLCHAIN_DIR="$TOOLCHAIN_ROOT/arm-gnu-toolchain-13.2.rel1-x86_64-aarch64-none-linux-gnu"
TOOLCHAIN_URL="https://developer.arm.com/-/media/Files/downloads/gnu/13.2.rel1/binrel/arm-gnu-toolchain-13.2.rel1-x86_64-aarch64-none-linux-gnu.tar.xz"

echo "== Host tools (apt) =="
if [ ! -f /etc/apt/sources.list.d/ubuntu.sources ]; then
    cat > /etc/apt/sources.list.d/ubuntu.sources << 'EOF'
Types: deb
URIs: http://archive.ubuntu.com/ubuntu/
Suites: noble noble-updates noble-security
Components: main universe multiverse restricted
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
fi
apt-get update
apt-get install -y bison flex bc device-tree-compiler swig python3 make gcc

echo "== Cross compiler (ARM GNU, workspace) =="
mkdir -p "$TOOLCHAIN_ROOT"
if [ -x "$TOOLCHAIN_DIR/bin/aarch64-none-linux-gnu-gcc" ]; then
    echo "toolchain already present: $TOOLCHAIN_DIR"
else
    cd "$TOOLCHAIN_ROOT"
    curl -L --fail -o arm-gnu-toolchain.tar.xz "$TOOLCHAIN_URL"
    tar -xf arm-gnu-toolchain.tar.xz
    rm -f arm-gnu-toolchain.tar.xz
fi

echo "== Check =="
"$TOOLCHAIN_DIR/bin/aarch64-none-linux-gnu-gcc" --version | head -1
for tool in bison flex bc dtc python3 make gcc; do
    command -v "$tool" >/dev/null && echo "$tool: $(command -v "$tool")"
done
echo "== Toolchain setup OK =="
echo "Use it with: CROSS_COMPILE=$TOOLCHAIN_DIR/bin/aarch64-none-linux-gnu- ./scripts/build.sh"
