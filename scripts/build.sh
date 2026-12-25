#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Loki-U-Boot build, ported from loki-bootloader (Makefile) and
# advan-x1-uboot/scripts/build.sh.
#
# loki-bootloader build, in brief:
#   make defconfig   -> tools/board.py generates board facts
#   make loki/sec/hyp -> each payload Makefile, CROSS_COMPILE
#     aarch64-linux-gnu-gcc, -ffreestanding -fno-pie -Os, -> .bin
#   make pack        -> tools/pack.py --stock lk.img --out lk_loki.img
#     --loki-bin loki.bin --sec-bin el3_ext.bin --hyp-bin loki_hyp.bin
#     [--payload u-boot.bin], mkimg container, Loki 64-byte header,
#     hook patch at HOOK_TARGET_INIT_CALL, verify with --verify
#   make test        -> pytest tests/
#
# Loki-U-Boot v1, ported:
#   - No sec/hyp/runtime, no firmware. No separate loki/sec/hyp builds.
#   - No patch series. Board support is direct in this tree.
#   - Two builds: U-Boot itself, which IS the loki subpartition,
#     and the loader stub, loki/stub, which loads it from the cave.
#     build.sh builds both, in that order. Pack without the stub
#     would produce a container that never enters U-Boot, so
#     pack fails closed if build/loki-stub.bin is missing.
#   - Pack: scripts/loki-tools/pack.py, --uboot build/u-boot.bin
#     --stub build/loki-stub.bin, hook patch, verify.
#
# Usage:
#   ./scripts/build.sh              # defconfig + build u-boot.bin
#   ./scripts/build.sh pack         # build + pack into lk_loki.img
#                                   # needs STOCK=<path/to/lk.img>
#   ./scripts/build.sh verify       # pack + verify the packed container
#   BOARD=advan_x1 JOBS=4 CROSS_COMPILE=aarch64-linux-gnu- ./scripts/build.sh
#
# Toolchain, setup by scripts/setup-toolchain.sh:
#   CROSS_COMPILE defaults to aarch64-linux-gnu-, from the ARM GNU
#   toolchain in ~/workspace/toolchains/, or from apt.
#   Host tools needed: bison, flex, bc, dtc, python3, make, gcc.
#   See scripts/setup-toolchain.sh. It is run once, not by this script.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
BOARD="${BOARD:-advan_x1}"
OUT="${OUT:-$REPO/build}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
MODE="${1:-build}"
# No legacy size cap. The old 1,966,080-byte cap, from
# advan-x1-uboot, assumed a fixed 0x210000..0x400000 window.
# The cap is computed at pack time: container_size minus
# what is occupied, stock subpartitions after security
# patches and cert2, plus the loki 512-byte mkimg header
# and 64-byte Loki header. Build only reports the size here.

# Toolchain: prefer the workspace ARM GNU toolchain, then PATH.
if [ -z "${CROSS_COMPILE:-}" ]; then
    for d in "$HOME"/workspace/toolchains/*/bin/aarch64-none-linux-gnu- \
             "$HOME"/workspace/toolchains/*/bin/aarch64-linux-gnu-; do
        if [ -x "${d}gcc" ]; then
            CROSS_COMPILE="$d"
            break
        fi
    done
    CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
fi
export CROSS_COMPILE

echo "== Loki-U-Boot build (board $BOARD, CROSS_COMPILE=$CROSS_COMPILE) =="
command -v "${CROSS_COMPILE}gcc" >/dev/null || {
    echo "FATAL: ${CROSS_COMPILE}gcc not found. Run scripts/setup-toolchain.sh first." >&2
    exit 1
}
for tool in bison flex bc dtc python3; do
    command -v "$tool" >/dev/null || {
        echo "FATAL: host tool $tool not found. Run scripts/setup-toolchain.sh first." >&2
        exit 1
    }
done

DEFCONFIG="${DEFCONFIG:-mt6789_advan_x1_defconfig}"
mkdir -p "$OUT"
echo "== Configuring $DEFCONFIG =="
make -C "$REPO" O="$OUT" "$DEFCONFIG"

echo "== Building u-boot.bin (-j$JOBS) =="
make -C "$REPO" O="$OUT" -j"$JOBS"

STUB_CFLAGS=""
if grep -q '^CONFIG_LOKI_BOOT_MODE="menu"' "$OUT/.config" 2>/dev/null; then
    STUB_CFLAGS="$STUB_CFLAGS -DLOKI_BOOT_MODE_MENU"
fi
echo "== Building loader stub =="
make -C "$REPO/loki/stub" CROSS_COMPILE="$CROSS_COMPILE" BUILD_DIR="$OUT" \
    EXTRA_CFLAGS="$STUB_CFLAGS"

# Loki sec is compile-time gated (CONFIG_LOKI_SEC in the U-Boot
# .config, written by the defconfig step above). When it is not
# set, no sec code is built and pack.py gets no --sec-cave, so
# bl2_ext is left unpatched and the image has no EL3 hook.
SEC_ENABLED=0
if grep -q "^CONFIG_LOKI_SEC=y" "$OUT/.config" 2>/dev/null; then
    SEC_ENABLED=1
fi

if [ "$SEC_ENABLED" = 1 ]; then
    UNIV_TAP=0
    if grep -q "^CONFIG_LOKI_SEC_UNIV_TAP=y" "$OUT/.config" 2>/dev/null; then
        UNIV_TAP=1
    fi
    echo "== Building EL3 sec hook (CONFIG_LOKI_SEC=y, UNIV_TAP=$UNIV_TAP) =="
    make -C "$REPO/loki/sec" CROSS_COMPILE="$CROSS_COMPILE" BUILD_DIR="$OUT/sec" LOKI_SEC=1 LOKI_UNIV_TAP="$UNIV_TAP"
else
    echo "== EL3 sec hook skipped (CONFIG_LOKI_SEC is not set) =="
fi

HYP_ENABLED=0
if grep -q "^CONFIG_LOKI_HYP=y" "$OUT/.config" 2>/dev/null; then
    HYP_ENABLED=1
fi
if [ "$HYP_ENABLED" = 1 ]; then
    echo "== Building EL2 loki_hyp (CONFIG_LOKI_HYP=y) =="
    make -C "$REPO/loki/hyp" CROSS_COMPILE="$CROSS_COMPILE" BUILD_DIR="$OUT/hyp"
else
    echo "== EL2 loki_hyp skipped (CONFIG_LOKI_HYP is not set) =="
fi

UBOOT_BIN="$OUT/u-boot.bin"
SIZE=$(wc -c < "$UBOOT_BIN")
echo "== Built $UBOOT_BIN ($SIZE bytes) =="
echo "== No legacy size cap; pack.py checks the container limit =="
(cd "$OUT" && sha256sum u-boot.bin u-boot.dtb > sha256sums.txt && cat sha256sums.txt)
echo "== Build OK =="

if [ "$MODE" = "build" ]; then
    exit 0
fi

# pack / verify need a stock lk.img, supplied by the user.
STOCK="${STOCK:-}"
[ -n "$STOCK" ] || {
    echo "FATAL: pack/verify needs STOCK=<path/to/lk.img>" >&2
    exit 2
}
[ -f "$OUT/loki-stub.bin" ] || {
    echo "FATAL: $OUT/loki-stub.bin is missing. The stub must be built before pack." >&2
    exit 1
}
SEC_CAVE_ARGS=()
if [ "$SEC_ENABLED" = 1 ]; then
    [ -f "$OUT/sec/bl2_ext_cave.bin" ] || {
        echo "FATAL: $OUT/sec/bl2_ext_cave.bin is missing. The sec hook must be built before pack." >&2
        exit 1
    }
    [ -f "$OUT/sec/el3_ext.bin" ] || {
        echo "FATAL: $OUT/sec/el3_ext.bin is missing. Stage-2 loki_sec must be built before pack." >&2
        exit 1
    }
    SEC_CAVE_ARGS=(--sec-cave "$OUT/sec/bl2_ext_cave.bin" --sec-bin "$OUT/sec/el3_ext.bin")
fi
if [ "$HYP_ENABLED" = 1 ]; then
    [ -f "$OUT/hyp/loki_hyp.bin" ] || {
        echo "FATAL: $OUT/hyp/loki_hyp.bin is missing. Hyp must be built before pack." >&2
        exit 1
    }
    SEC_CAVE_ARGS+=(--hyp-bin "$OUT/hyp/loki_hyp.bin")
fi
PACKED="$OUT/lk_loki.img"
PACK_EXTRA_ARGS=()
if grep -q '^CONFIG_LOKI_NO_DISPLAY=y' "$OUT/.config" 2>/dev/null; then
    PACK_EXTRA_ARGS+=(--no-display-init)
fi
echo "== Packing $PACKED =="
python3 "$REPO/scripts/loki-tools/pack.py" --board "$BOARD" \
    --stock "$STOCK" --out "$PACKED" --uboot "$UBOOT_BIN" --stub "$OUT/loki-stub.bin" \
    "${SEC_CAVE_ARGS[@]}" "${PACK_EXTRA_ARGS[@]}"

if [ "$MODE" = "verify" ]; then
    echo "== Verifying $PACKED =="
    python3 "$REPO/scripts/loki-tools/pack.py" --board "$BOARD" --verify "$PACKED"
fi
echo "== Pack OK: $PACKED =="
