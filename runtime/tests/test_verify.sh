#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Host-side verification test for the v4 Loki sec ring ABI.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)
BUILD=${BUILD:-$ROOT/runtime/build/bin/host}
CC=${CC:-gcc}

mkdir -p "$BUILD"
$CC -O2 -Wall -Wextra -Werror -I"$ROOT/loki/sec" \
    -o "$BUILD/gen_ring" "$HERE/gen_ring.c"
make -C "$ROOT/runtime" -s

TMP=${TMPDIR:-/tmp}
good="$TMP/loki-ring-good.bin"

"$BUILD/gen_ring" good "$good"
out=$("$BUILD/loki" sec smc dump --file "$good" --verify)
printf '%s\n' "$out"
printf '%s\n' "$out" | grep -q 'verify: OK'
printf '%s\n' "$out" | grep -q 'boot_id=0x5a5a1234'
printf '%s\n' "$out" | grep -q 'markers=1'

"$BUILD/gen_ring" badrec "$TMP/loki-ring-badrec.bin"
set +e
out=$("$BUILD/loki" sec smc dump --file "$TMP/loki-ring-badrec.bin" --verify)
rc=$?
set -e
printf '%s\n' "$out"
[ "$rc" -ne 0 ]
printf '%s\n' "$out" | grep -q 'damaged record seq=2'
printf '%s\n' "$out" | grep -q 'verify: FAILED'

"$BUILD/gen_ring" badhdr "$TMP/loki-ring-badhdr.bin"
set +e
out=$("$BUILD/loki" sec smc dump --file "$TMP/loki-ring-badhdr.bin" --verify)
rc=$?
set -e
printf '%s\n' "$out"
[ "$rc" -ne 0 ]
printf '%s\n' "$out" | grep -q 'header invalid; recovered'

"$BUILD/gen_ring" badcrc "$TMP/loki-ring-badcrc.bin"
set +e
out=$("$BUILD/loki" sec smc dump --file "$TMP/loki-ring-badcrc.bin" --verify)
rc=$?
set -e
[ "$rc" -ne 0 ]
printf '%s\n' "$out" | grep -q 'damaged record seq=3'

# Normal dump should still print valid records and the marker.
out=$("$BUILD/loki" sec smc dump --file "$good" --all)
printf '%s\n' "$out" | grep -q 'LOKI_MARK'
printf '%s\n' "$out" | grep -q 'verify' && exit 1 || true

echo "gen_ring: PASS"
