#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/loki-tools/pack.py — pack Loki-U-Boot into a stock lk.img, or verify one.

Ported from loki-bootloader/tools/pack.py, adapted for Loki-U-Boot v1.

Differences from loki-bootloader, by design:
  - v1 only, subpartition only. No replace-lk, no cave, no sec/hyp,
    no tee, no mainline_android hooks.
  - The `loki` subpartition IS U-Boot itself (u-boot.bin), with the
    64-byte Loki header from mkimg.py: magic "LOKI", version 3,
    build-id sha256, payload_sz, CRC32. One build ID, one subpartition.
  - Board facts come from loki/boards/aarch64/<board>/board.json,
    not from loki-bootloader's board.py.
  - cert2 and security patches ARE applied, ported verbatim
    from loki-bootloader/tools/cert2.py and patches.py.
    cert mode "override", 5 patch rules, 10 expected counts,
    from loki-bootloader's verified board.json.
  - Size cap is not a fixed number. It is computed at pack
    time: container_size minus what is already occupied.
    Occupied is the stock subpartitions, after security
    patches and cert2 override, with their mkimg headers
    and alignment padding, plus the loki subpartition's own
    512-byte mkimg header and 64-byte Loki header. So
    max U-Boot = container_size - occupied - 512 - 64,
    rounded down to the 16-byte alignment. The old fixed
    1,966,080-byte cap, from advan-x1-uboot, is legacy
    and removed. Pack fails closed if U-Boot is bigger
    than the space that is actually free.
  - Hook patching is NOT done here yet. The stock LK hook at
    HOOK_TARGET_INIT_CALL (caller 0xFFFF000050F04A2C, stock target
    0xFFFF000050F46378) must branch to a loader stub that loads
    the `loki` subpartition and calls loki_entry(). That loader
    stub does not exist yet. Packing a container without it would
    silently produce a container that never enters U-Boot, so
    pack.py fails closed: it injects the subpartition, but it
    does not patch the hook, and verify() does not claim the
    hook is patched. The hook patch is the next step, not this one.

Usage:
  pack.py --board advan_x1 --stock <lk.img> --out <lk_loki.img>
          --uboot <u-boot.bin> [--strict-sha]
  pack.py --board advan_x1 --verify <lk_loki.img>
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import cert2
import mkimg
import patches
from mkimg import Container, MkimgError, Subpartition


def apply_cert_config(cert_mode, allow_no_cert, subpartitions):
    """Apply board cert2 bypass mode, or fail closed if none is set."""
    if cert_mode is None or cert_mode == "none":
        if not allow_no_cert:
            raise PackError(
                "no cert config for this board (cert.mode is empty); "
                "refusing to pack (use --allow-no-cert for fixtures only)")
        return []
    if cert_mode not in cert2.CERT_BYPASS_MODES:
        raise PackError("unsupported cert mode %r (expected %s)"
                        % (cert_mode, ", ".join(cert2.CERT_BYPASS_MODES)))
    return cert2.apply_cert2_overrides(subpartitions, cert_mode)


class PackError(Exception):
    pass


def load_board(board):
    # pack.py is in scripts/loki-tools/, repo root is two levels up.
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.dirname(os.path.dirname(here))
    path = os.path.join(root, "loki", "boards", "aarch64", board, "board.json")
    if not os.path.exists(path):
        raise PackError("board.json not found: %s" % path)
    with open(path) as f:
        return json.load(f)


def parse_int(value):
    if isinstance(value, int):
        return value
    return int(str(value), 0)


def derive_build_id(board):
    try:
        rev = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"],
            stderr=subprocess.DEVNULL).decode().strip()
    except Exception:
        rev = "nogit"
    return "%s-%s" % (rev, board)


def make_loki_subpart(raw_payload, build_id, maddr=0):
    hdr = mkimg.build_loki_subpart_header(build_id, raw_payload)
    blob = hdr + raw_payload
    return Subpartition(
        name="loki",
        offset=0,
        dsize=len(blob),
        align=16,
        header=mkimg.build_mkimg_header("loki", len(blob), align=16, maddr=maddr),
        data=bytearray(blob),
        is_primary=False,
    )


def pack(board, stock_path, out_path, uboot_path, strict_sha=False,
         allow_no_cert=False, allow_no_patches=False):
    data = load_board(board)
    container_size = parse_int(data["container_size"])

    with open(stock_path, "rb") as f:
        stock_raw = f.read()
    if strict_sha:
        actual = hashlib.sha256(stock_raw).hexdigest().lower()
        expected = str(data["stock_lk_sha256"]).lower()
        if actual != expected:
            raise PackError("stock_lk_sha256 mismatch: expected %s, got %s"
                            % (expected, actual))

    with open(uboot_path, "rb") as f:
        uboot_raw = f.read()
    if not uboot_raw:
        raise PackError("u-boot.bin is empty: %s" % uboot_path)
    # No legacy size cap. The real limit is the container, checked
    # below: packed blob must fit container_size.

    stock = Container.parse(stock_raw)
    if stock.has("loki"):
        raise PackError("stock container already has a 'loki' subpartition")
    if stock.find_subpartition("lk") is None:
        raise PackError("stock container needs a 'lk' subpartition")

    # Security patches first, on stock subpartitions only, fail closed
    # on count mismatch. Then cert2, on stock subpartitions only
    # (loki is not added yet, and cert skips Loki subpartitions).
    # Then the free space is computed from what is actually occupied.
    if not allow_no_patches:
        hits = patches.apply_board_patches(stock.subpartitions, data)
        print("pack.py: security patches applied: %d hits" % len(hits))

    cert_mode = (data.get("cert") or {}).get("mode")
    overridden = apply_cert_config(cert_mode, allow_no_cert,
                                   list(stock.subpartitions))
    if overridden:
        print("pack.py: cert2 override applied to: %s" % ", ".join(overridden))

    # Size cap: container minus occupied. Occupied is the stock
    # subpartitions, after patches and cert2, serialised with
    # their mkimg headers and alignment padding. The loki
    # subpartition itself needs 512 mkimg header + 64 Loki
    # header, and its payload is padded to 16 bytes.
    occupied = len(Container(stock.subpartitions).to_bytes())
    available = container_size - occupied - mkimg.MKIMG_HDR_SZ - mkimg.LOKI_HEADER.size
    available = (available // 16) * 16
    if len(uboot_raw) > available:
        raise PackError(
            "u-boot.bin is %d bytes, over the free space %d bytes "
            "(container %d - occupied %d - mkimg header %d - Loki header %d)"
            % (len(uboot_raw), available, container_size, occupied,
               mkimg.MKIMG_HDR_SZ, mkimg.LOKI_HEADER.size))
    print("pack.py: free space for u-boot: %d bytes "
          "(container %d - occupied %d - headers %d)"
          % (available, container_size, occupied,
             mkimg.MKIMG_HDR_SZ + mkimg.LOKI_HEADER.size))

    build_id = derive_build_id(board)
    lk_maddr = parse_int(data["lk"]["load_addr"]) & 0xFFFFFFFF

    subparts = list(stock.subpartitions)
    subparts.append(make_loki_subpart(uboot_raw, build_id, maddr=lk_maddr))

    Container(subparts).normalize_list_end()
    blob = Container(subparts).to_bytes()
    if len(blob) > container_size:
        raise PackError("packed container is %d bytes, larger than %d"
                        % (len(blob), container_size))
    blob += b"\x00" * (container_size - len(blob))

    out_dir = os.path.dirname(os.path.abspath(out_path))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(blob)
    print("pack.py: %s packed (subpartition, build_id=%s, %d bytes, "
          "u-boot %d bytes)" % (board, build_id, len(blob), len(uboot_raw)))
    print("pack.py: NOTE: LK hook at HOOK_TARGET_INIT_CALL is NOT patched "
          "yet. No loader stub exists. This container will not enter "
          "U-Boot until the hook patch lands.")
    return build_id


def verify(board, path):
    data = load_board(board)
    container_size = parse_int(data["container_size"])

    with open(path, "rb") as f:
        blob = f.read()
    if len(blob) != container_size:
        raise PackError("verify: container size is %d, expected %d"
                        % (len(blob), container_size))
    cont = Container.parse(blob)
    if "loki" not in cont.names():
        raise PackError("verify: missing subpartition 'loki'")
    if "lk" not in cont.names():
        raise PackError("verify: subpartition mode must keep stock 'lk'")

    raw_sp = cont.find("loki")
    version, build_id, _flags, pay_off, pay_sz, hdr_crc = \
        mkimg.parse_loki_subpart_full(raw_sp)
    if version != mkimg.LOKI_SUBPART_VERSION:
        raise PackError("verify: 'loki' has Loki header version %d, expected %d"
                        % (version, mkimg.LOKI_SUBPART_VERSION))
    if pay_sz == 0 or pay_sz > container_size:
        raise PackError("verify: 'loki' payload size %d outside 1..%d"
                        % (pay_sz, container_size))
    if pay_off + pay_sz != len(raw_sp):
        raise PackError("verify: 'loki' payload length mismatch")
    actual_crc = zlib.crc32(raw_sp[pay_off:pay_off + pay_sz]) & 0xFFFFFFFF
    if actual_crc != hdr_crc:
        raise PackError("verify: 'loki' CRC32 mismatch (0x%08x != 0x%08x)"
                        % (actual_crc, hdr_crc))

    cert_mode = (data.get("cert") or {}).get("mode")
    if cert_mode in cert2.CERT_BYPASS_MODES:
        verified = cert2.verify_cert2_overrides(cont.subpartitions, cert_mode)
        if verified:
            print("verify: cert2 OK for: %s" % ", ".join(verified))

    print("verify: %s OK (subpartition, build_id sha256 %s, u-boot %d bytes)"
          % (board, build_id.hex(), pay_sz))
    print("verify: NOTE: LK hook is NOT verified. Hook patching is not "
          "implemented yet.")
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description="Pack or verify Loki-U-Boot")
    ap.add_argument("--board", default="advan_x1", help="board slug, e.g. advan_x1")
    ap.add_argument("--stock", help="stock lk.img container")
    ap.add_argument("--out", help="output container path")
    ap.add_argument("--uboot", help="u-boot.bin to pack as the 'loki' subpartition")
    ap.add_argument("--verify", metavar="FILE", help="verify a packed container")
    ap.add_argument("--strict-sha", action="store_true",
                    help="verify stock SHA-256 matches board.json")
    ap.add_argument("--allow-no-cert", action="store_true",
                    help="pack without a cert config (fixtures only)")
    ap.add_argument("--allow-no-patches", action="store_true",
                    help="skip static security patches")
    args = ap.parse_args(argv)

    try:
        if args.verify:
            verify(args.board, args.verify)
            return 0
        if not args.stock or not args.out or not args.uboot:
            ap.error("pack needs --stock, --out, and --uboot")
        pack(args.board, args.stock, args.out, args.uboot,
             strict_sha=args.strict_sha,
             allow_no_cert=args.allow_no_cert,
             allow_no_patches=args.allow_no_patches)
        return 0
    except (PackError, MkimgError, patches.PatchVerificationError,
            cert2.Cert2VerificationError) as e:
        print("pack.py: error: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
