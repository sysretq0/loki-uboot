#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/loki-tools/pack.py — pack Loki-U-Boot into a stock lk.img, or verify one.

Ported from loki-bootloader/tools/pack.py, adapted for Loki-U-Boot v1.

Differences from loki-bootloader, by design:
  - v1 only, subpartition only. No replace-lk, no sec/hyp,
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
  - Hook patching IS done here, ported from loki-bootloader.
    The stub binary, build/loki-stub.bin, is injected into
    the LK cave, DEADCODE_MSDC_EMMC at 0xFFFF000050F1F240,
    27,552 bytes, and the hook at HOOK_TARGET_INIT_CALL
    (caller 0xFFFF000050F04A2C, stock target 0xFFFF000050F46378)
    is patched from `bl target_init` to `bl cave_start`.
    Pack fails closed if the stock opcode does not match.
    The cave holds ONLY the stub, not Loki itself. Loki
    itself is U-Boot, in the `loki` subpartition, loaded
    by the stub.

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
from arch_enc import encode_bl, encode_hook_call
from mkimg import Container, MkimgError, Subpartition

# Hook, v1: HOOK_TARGET_INIT_CALL, caller in bootstrap2(),
# stock target is the empty target_init stub.
# All values come from board.json "hook", per board.
# Nothing here is hardcoded for Advan.
LK_LOAD_VA = 0xFFFF000050F00000


def hook_values(data):
    hook = data.get("hook") or {}
    for k in ("caller_va", "stock_target_va", "cave_va", "cave_size"):
        if k not in hook:
            raise PackError("board.json is missing hook.%s; "
                            "a board must port its hook facts" % k)
    return (parse_int(hook["caller_va"]),
            parse_int(hook["stock_target_va"]),
            parse_int(hook["cave_va"]),
            int(hook["cave_size"]))


def el3_values(data):
    el3 = data.get("el3") or {}
    for k in ("cave_offset", "cave_size_bytes", "hook_offset",
              "stock_target_offset"):
        if k not in el3:
            raise PackError("board.json is missing el3.%s; "
                            "a board must port its bl2_ext EL3 facts" % k)
    return (parse_int(el3["cave_offset"]),
            int(el3["cave_size_bytes"]),
            parse_int(el3["hook_offset"]),
            parse_int(el3["stock_target_offset"]))


def no_display_values(data):
    nd = data.get("no_display") or {}
    patches = nd.get("patches")
    if not patches:
        raise PackError("board.json is missing no_display.patches")
    out = []
    for item in patches:
        for k in ("name", "stock_hex", "patch_hex"):
            if k not in item:
                raise PackError("board.json no_display patch missing %s" % k)
        if "offset" not in item and "va" not in item:
            raise PackError("board.json no_display patch missing offset/va")
        target = item.get("target", "lk")
        if "offset" in item:
            off = parse_int(item["offset"])
        else:
            va = parse_int(item["va"])
            off = va - LK_LOAD_VA
        stock_b = bytes.fromhex(item["stock_hex"])
        repl = bytes.fromhex(item["patch_hex"])
        if len(stock_b) != len(repl) or not stock_b:
            raise PackError("no_display patch %s stock/patch length mismatch"
                            % item["name"])
        out.append((target, item["name"], off, stock_b, repl))
    return out


def apply_no_display(stock, data):
    grouped = {}
    for target, name, off, stock_b, repl in no_display_values(data):
        grouped.setdefault(target, []).append((name, off, stock_b, repl))
    applied = []
    for target, patches in grouped.items():
        sp = stock.find_subpartition(target)
        if sp is None:
            raise PackError("no-display patch needs stock subpartition '%s'"
                            % target)
        buf = bytearray(sp.data)
        for name, off, stock_b, repl in patches:
            if off < 0 or off + len(stock_b) > len(buf):
                raise PackError("no-display patch %s outside '%s'"
                                % (name, target))
            cur = bytes(buf[off:off + len(stock_b)])
            if cur != stock_b:
                raise PackError("no-display patch %s stock bytes mismatch at "
                                "%s+0x%x: expected %s, got %s; refusing to patch"
                                % (name, target, off, stock_b.hex(), cur.hex()))
            buf[off:off + len(repl)] = repl
            applied.append(name)
        sp.data = bytes(buf)
    print("pack.py: no-display patches applied (%s)" % ", ".join(applied))


def inject_bl2_ext_hook(stock, cave_raw, data):
    """Inject the EL3 cave patcher into bl2_ext and patch hook -> cave.

    The cave binary (bl2_ext_cave.bin) is the bl2_ext hook with the
    BL31 hook blob embedded. bl2_ext runs it when it loads BL31, and
    it patches BL31 in memory before BL31 starts. Fail-closed: the
    stock opcode at the hook offset must be a BL to the stock target,
    and the cave binary must fit the cave budget.
    """
    cave_off, cave_budget, hook_off, stock_target_off = el3_values(data)
    bl2_sp = stock.find_subpartition("bl2_ext")
    if bl2_sp is None:
        raise PackError("bl2_ext hook needs a stock 'bl2_ext' subpartition")
    if not cave_raw or len(cave_raw) > cave_budget:
        raise PackError("bl2_ext cave size %d outside budget 1..%d"
                        % (len(cave_raw), cave_budget))
    if cave_off < 0 or cave_off + len(cave_raw) > len(bl2_sp.data):
        raise PackError(
            "bl2_ext cave [0x%x..0x%x) outside 'bl2_ext' size 0x%x"
            % (cave_off, cave_off + len(cave_raw), len(bl2_sp.data)))
    if hook_off < 0 or hook_off + 4 > len(bl2_sp.data):
        raise PackError("bl2_ext hook_off 0x%x outside 'bl2_ext'" % hook_off)
    expected_orig = encode_bl(hook_off, stock_target_off)
    actual_orig = bytes(bl2_sp.data[hook_off:hook_off + 4])
    if actual_orig != expected_orig:
        raise PackError(
            "stock 'bl2_ext' opcode mismatch at 0x%x: expected %s, got %s; "
            "refusing to patch"
            % (hook_off, expected_orig.hex(), actual_orig.hex()))
    buf = bytearray(bl2_sp.data)
    buf[cave_off:cave_off + len(cave_raw)] = cave_raw
    buf[hook_off:hook_off + 4] = encode_bl(hook_off, cave_off)
    bl2_sp.data = bytes(buf)
    print("pack.py: bl2_ext EL3 hook injected into cave (%d bytes), "
          "hook 0x%x patched to cave 0x%x"
          % (len(cave_raw), hook_off, cave_off))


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


def make_loki_subpart(raw_payload, build_id, maddr=0, name=mkimg.LOKI_SUBPART_NAME):
    hdr = mkimg.build_loki_subpart_header(build_id, raw_payload)
    blob = hdr + raw_payload
    return Subpartition(
        name=name,
        offset=0,
        dsize=len(blob),
        align=16,
        header=mkimg.build_mkimg_header(name, len(blob), align=16, maddr=maddr),
        data=bytearray(blob),
        is_primary=False,
    )


def pack(board, stock_path, out_path, uboot_path, strict_sha=False,
         allow_no_cert=False, allow_no_patches=False, stub_path=None,
         sec_cave_path=None, sec_bin_path=None, no_display=False,
         hyp_bin_path=None):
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

    stub_raw = b""
    if stub_path:
        with open(stub_path, "rb") as f:
            stub_raw = f.read()
        _, _, _, cave_size = hook_values(data)
        if len(stub_raw) > cave_size:
            raise PackError("loki-stub.bin is %d bytes, over cave size %d"
                            % (len(stub_raw), cave_size))

    sec_cave_raw = b""
    if sec_cave_path:
        with open(sec_cave_path, "rb") as f:
            sec_cave_raw = f.read()
        if not sec_cave_raw:
            raise PackError("bl2_ext cave binary is empty: %s" % sec_cave_path)

    sec_raw = b""
    if sec_bin_path:
        el3_cfg = data.get("el3") or {}
        if "ext_max_size" not in el3_cfg or "ext_load_addr" not in el3_cfg:
            raise PackError("board '%s' lacks el3 Stage-2 config for --sec-bin" % board)
        ext_max = parse_int(el3_cfg["ext_max_size"])
        with open(sec_bin_path, "rb") as f:
            sec_raw = f.read()
        if len(sec_raw) < 16 or sec_raw[4:8] != b"LK3X":
            raise PackError("el3_ext.bin missing LK3X header: %s" % sec_bin_path)
        if len(sec_raw) > ext_max:
            raise PackError("el3_ext.bin is %d bytes, over budget %d"
                            % (len(sec_raw), ext_max))

    hyp_raw = b""
    if hyp_bin_path:
        hyp_cfg = data.get("hyp") or {}
        if "load_addr" not in hyp_cfg or "max_size" not in hyp_cfg:
            raise PackError("board '%s' lacks hyp config for --hyp-bin" % board)
        hyp_max = parse_int(hyp_cfg["max_size"])
        with open(hyp_bin_path, "rb") as f:
            hyp_raw = f.read()
        if len(hyp_raw) < 16 or hyp_raw[4:8] != b"LKH2":
            raise PackError("loki_hyp.bin missing LKH2 header: %s" % hyp_bin_path)
        if len(hyp_raw) > hyp_max:
            raise PackError("loki_hyp.bin is %d bytes, over budget %d"
                            % (len(hyp_raw), hyp_max))

    stock = Container.parse(stock_raw)
    if stock.has("loki"):
        raise PackError("stock container already has a 'loki' subpartition")
    if stock.has(mkimg.LOKI_SEC_SUBPART_NAME):
        raise PackError("stock container already has a '%s' subpartition"
                        % mkimg.LOKI_SEC_SUBPART_NAME)
    if stock.has(mkimg.LOKI_HYP_SUBPART_NAME):
        raise PackError("stock container already has a '%s' subpartition"
                        % mkimg.LOKI_HYP_SUBPART_NAME)
    if stock.find_subpartition("lk") is None:
        raise PackError("stock container needs a 'lk' subpartition")

    if no_display:
        apply_no_display(stock, data)

    # Loader stub, ported from loki-bootloader _inject_lk_hook.
    # Inject the stub into the LK cave, then patch the hook.
    # The cave holds only the stub, not Loki itself.
    # This runs BEFORE security patches and cert2, so cert2
    # is computed from the final lk, with the stub in it.
    if stub_raw:
        hook_caller, hook_stock, hook_cave, _ = hook_values(data)
        lk_sp = stock.find_subpartition("lk")
        cave_off = hook_cave - LK_LOAD_VA
        hook_off = hook_caller - LK_LOAD_VA
        expected = encode_hook_call("aarch64", hook_caller, hook_stock)
        if lk_sp.data[hook_off:hook_off + 4] != expected:
            raise PackError(
                "hook at 0x%X is not 'bl target_init' (got %s, expected %s); "
                "refusing to patch"
                % (hook_caller, lk_sp.data[hook_off:hook_off + 4].hex(),
                   expected.hex()))
        patched = encode_hook_call("aarch64", hook_caller, hook_cave)
        lk_data = bytearray(lk_sp.data)
        lk_data[cave_off:cave_off + len(stub_raw)] = stub_raw
        lk_data[hook_off:hook_off + 4] = patched
        lk_sp.data = bytes(lk_data)
        print("pack.py: loader stub injected into cave (%d bytes), "
              "hook patched to 0x%X" % (len(stub_raw), hook_cave))
    else:
        print("pack.py: WARNING: no --stub given, hook NOT patched. "
              "This container will not enter U-Boot.")

    # EL3 hook, via bl2_ext. Inject the bl2_ext cave patcher into the
    # bl2_ext subpartition, so bl2_ext installs the BL31 hook when it
    # loads BL31. This runs BEFORE security patches and cert2, so cert2
    # is computed from the final bl2_ext, with the hook in it.
    # The hook is present but dormant unless tracing is enabled via
    # the persistent sec config. Nothing is active by default.
    if sec_cave_raw:
        inject_bl2_ext_hook(stock, sec_cave_raw, data)
    else:
        print("pack.py: no --sec-cave given, EL3 hook NOT installed. "
              "The sec command will report the hook as not present.")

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
    sec_occupied = 0
    if sec_raw:
        sec_blob_aligned = ((mkimg.LOKI_HEADER.size + len(sec_raw) + 15) // 16) * 16
        sec_occupied = mkimg.MKIMG_HDR_SZ + sec_blob_aligned
    hyp_occupied = 0
    if hyp_raw:
        hyp_blob_aligned = ((mkimg.LOKI_HEADER.size + len(hyp_raw) + 15) // 16) * 16
        hyp_occupied = mkimg.MKIMG_HDR_SZ + hyp_blob_aligned
    available = (container_size - occupied - sec_occupied - hyp_occupied -
                 mkimg.MKIMG_HDR_SZ - mkimg.LOKI_HEADER.size)
    available = (available // 16) * 16
    if len(uboot_raw) > available:
        raise PackError(
            "u-boot.bin is %d bytes, over the free space %d bytes "
            "(container %d - occupied %d - loki_sec %d - mkimg header %d - Loki header %d)"
            % (len(uboot_raw), available, container_size, occupied, sec_occupied,
               mkimg.MKIMG_HDR_SZ, mkimg.LOKI_HEADER.size))
    print("pack.py: free space for u-boot: %d bytes "
          "(container %d - occupied %d - loki_sec %d - headers %d)"
          % (available, container_size, occupied, sec_occupied,
             mkimg.MKIMG_HDR_SZ + mkimg.LOKI_HEADER.size))

    build_id = derive_build_id(board)
    lk_maddr = parse_int(data["lk"]["load_addr"]) & 0xFFFFFFFF

    subparts = list(stock.subpartitions)
    subparts.append(make_loki_subpart(uboot_raw, build_id, maddr=lk_maddr,
                                      name=mkimg.LOKI_SUBPART_NAME))
    if sec_raw:
        ext_maddr = parse_int(data["el3"]["ext_load_addr"]) & 0xFFFFFFFF
        subparts.append(make_loki_subpart(sec_raw, build_id, maddr=ext_maddr,
                                          name=mkimg.LOKI_SEC_SUBPART_NAME))
    if hyp_raw:
        hyp_maddr = parse_int(data["hyp"]["load_addr"]) & 0xFFFFFFFF
        subparts.append(make_loki_subpart(hyp_raw, build_id, maddr=hyp_maddr,
                                          name=mkimg.LOKI_HYP_SUBPART_NAME))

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
    sec_msg = (", %s %d bytes" % (mkimg.LOKI_SEC_SUBPART_NAME, len(sec_raw))
               if sec_raw else "")
    hyp_msg = (", %s %d bytes" % (mkimg.LOKI_HYP_SUBPART_NAME, len(hyp_raw))
               if hyp_raw else "")
    print("pack.py: %s packed (subpartition, build_id=%s, %d bytes, "
          "u-boot %d bytes%s%s)" % (board, build_id, len(blob), len(uboot_raw),
                                     sec_msg, hyp_msg))
    return build_id


def _verify_loki_subpart(cont, name, max_payload):
    sp = cont.find_subpartition(name)
    raw_sp = cont.find(name)
    version, build_id, _flags, pay_off, pay_sz, hdr_crc = \
        mkimg.parse_loki_subpart_full(raw_sp)
    if version != mkimg.LOKI_SUBPART_VERSION:
        raise PackError("verify: '%s' has Loki header version %d, expected %d"
                        % (name, version, mkimg.LOKI_SUBPART_VERSION))
    if pay_sz == 0 or pay_sz > max_payload:
        raise PackError("verify: '%s' payload size %d outside 1..%d"
                        % (name, pay_sz, max_payload))
    if pay_off + pay_sz != len(raw_sp):
        raise PackError("verify: '%s' payload length mismatch" % name)
    actual_crc = zlib.crc32(raw_sp[pay_off:pay_off + pay_sz]) & 0xFFFFFFFF
    if actual_crc != hdr_crc:
        raise PackError("verify: '%s' CRC32 mismatch (0x%08x != 0x%08x)"
                        % (name, actual_crc, hdr_crc))
    return build_id, pay_off, pay_sz, raw_sp, sp.maddr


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

    build_id, _pay_off, pay_sz, _raw_sp, _loki_maddr = \
        _verify_loki_subpart(cont, "loki", container_size)

    cert_mode = (data.get("cert") or {}).get("mode")
    if cert_mode in cert2.CERT_BYPASS_MODES:
        verified = cert2.verify_cert2_overrides(cont.subpartitions, cert_mode)
        if verified:
            print("verify: cert2 OK for: %s" % ", ".join(verified))

    # Hook check: lk subpartition must branch to the cave, and the
    # cave must start with the stub. The stub entry is a branch
    # to the trampoline, so the first word is a `b` to within
    # the stub, not the stock dead-code bytes.
    lk_sp = cont.find_subpartition("lk")
    if lk_sp is None:
        raise PackError("verify: missing subpartition 'lk'")
    hook_caller, _hook_stock, hook_cave, _ = hook_values(data)
    hook_off = hook_caller - LK_LOAD_VA
    patched = encode_hook_call("aarch64", hook_caller, hook_cave)
    if lk_sp.data[hook_off:hook_off + 4] != patched:
        raise PackError("verify: LK hook is not patched to the cave "
                        "(got %s, expected %s)"
                        % (lk_sp.data[hook_off:hook_off + 4].hex(),
                           patched.hex()))
    cave_off = hook_cave - LK_LOAD_VA
    cave = lk_sp.data[cave_off:cave_off + 4]
    # Stub entry starts with `stp x29, x30, [sp, #-32]!`,
    # opcode 0xa9be7bfd, little-endian bytes fd7bbea9.
    if cave != bytes.fromhex("fd7bbea9"):
        raise PackError("verify: cave does not start with the stub entry "
                        "(got %s)" % cave.hex())
    print("verify: hook OK (bl 0x%X -> cave 0x%X, stub present)"
          % (hook_caller, hook_cave))

    nd_patched = []
    for target, name, off, stock_b, repl in no_display_values(data):
        sp = cont.find_subpartition(target)
        if sp is None:
            raise PackError("verify: no-display target '%s' missing" % target)
        cur = bytes(sp.data[off:off + len(stock_b)])
        if cur == repl:
            nd_patched.append(name)
        elif cur != stock_b:
            raise PackError("verify: no-display site %s has unexpected bytes "
                            "at %s+0x%x (got %s)"
                            % (name, target, off, cur.hex()))
    if nd_patched:
        print("verify: no-display OK (patched: %s)" % ", ".join(nd_patched))

    # EL3 hook check: bl2_ext must branch to the cave at the hook
    # offset, and the cave must start with the bl2_ext hook entry
    # (`stp x29, x30, [sp, #-32]!`, opcode 0xa9be7bfd). If the image
    # was packed without --sec-cave, this is a warning, not an error.
    bl2_sp = cont.find_subpartition("bl2_ext")
    el3_hook_installed = False
    if bl2_sp is not None:
        cave_off, _cave_budget, hook_off, _stock = el3_values(data)
        patched_bl = encode_bl(hook_off, cave_off)
        if bl2_sp.data[hook_off:hook_off + 4] == patched_bl:
            cave = bl2_sp.data[cave_off:cave_off + 4]
            if cave == bytes.fromhex("fd7bbea9"):
                el3_hook_installed = True
                print("verify: EL3 hook OK (bl2_ext bl 0x%x -> cave 0x%x, "
                      "hook present)" % (hook_off, cave_off))
            else:
                print("verify: WARNING: bl2_ext hook patched but cave does "
                      "not start with the hook entry (got %s)" % cave.hex())
        else:
            print("verify: EL3 hook not installed (bl2_ext not patched)")

    sec_name = mkimg.LOKI_SEC_SUBPART_NAME
    if el3_hook_installed and sec_name not in cont.names():
        raise PackError("verify: EL3 Stage-1 hook installed but missing '%s' subpartition"
                        % sec_name)
    if sec_name in cont.names():
        el3_cfg = data.get("el3") or {}
        sec_budget = parse_int(el3_cfg["ext_max_size"])
        sec_expected_maddr = parse_int(el3_cfg["ext_load_addr"]) & 0xFFFFFFFF
        sec_bid, sec_off, sec_sz, sec_raw_sp, sec_maddr = \
            _verify_loki_subpart(cont, sec_name, sec_budget)
        if sec_bid != build_id:
            raise PackError("verify: '%s' build_id mismatch (%s != %s)"
                            % (sec_name, sec_bid.hex(), build_id.hex()))
        if sec_maddr != sec_expected_maddr:
            raise PackError("verify: '%s' maddr 0x%08x != expected 0x%08x"
                            % (sec_name, sec_maddr, sec_expected_maddr))
        if sec_sz < 16 or sec_raw_sp[sec_off + 4:sec_off + 8] != b"LK3X":
            raise PackError("verify: '%s' payload missing LK3X Stage-2 header" % sec_name)
        print("verify: %s OK (%d bytes, maddr=0x%08x, build_id match)"
              % (sec_name, sec_sz, sec_maddr))

    hyp_name = mkimg.LOKI_HYP_SUBPART_NAME
    if hyp_name in cont.names():
        hyp_cfg = data.get("hyp") or {}
        hyp_budget = parse_int(hyp_cfg["max_size"])
        hyp_expected_maddr = parse_int(hyp_cfg["load_addr"]) & 0xFFFFFFFF
        hyp_bid, hyp_off, hyp_sz, hyp_raw_sp, hyp_maddr = \
            _verify_loki_subpart(cont, hyp_name, hyp_budget)
        if hyp_bid != build_id:
            raise PackError("verify: '%s' build_id mismatch (%s != %s)"
                            % (hyp_name, hyp_bid.hex(), build_id.hex()))
        if hyp_maddr != hyp_expected_maddr:
            raise PackError("verify: '%s' maddr 0x%08x != expected 0x%08x"
                            % (hyp_name, hyp_maddr, hyp_expected_maddr))
        if hyp_sz < 16 or hyp_raw_sp[hyp_off + 4:hyp_off + 8] != b"LKH2":
            raise PackError("verify: '%s' payload missing LKH2 hyp header" % hyp_name)
        print("verify: %s OK (%d bytes, maddr=0x%08x, build_id match)"
              % (hyp_name, hyp_sz, hyp_maddr))

    print("verify: %s OK (subpartition, build_id sha256 %s, u-boot %d bytes)"
          % (board, build_id.hex(), pay_sz))
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description="Pack or verify Loki-U-Boot")
    ap.add_argument("--board", default="advan_x1", help="board slug, e.g. advan_x1")
    ap.add_argument("--stock", help="stock lk.img container")
    ap.add_argument("--out", help="output container path")
    ap.add_argument("--uboot", help="u-boot.bin to pack as the 'loki' subpartition")
    ap.add_argument("--stub", help="loki-stub.bin to inject into the LK cave")
    ap.add_argument("--sec-cave", help="bl2_ext_cave.bin to inject into bl2_ext (EL3 hook)")
    ap.add_argument("--sec-bin", help="el3_ext.bin to pack as the 'loki_sec' subpartition")
    ap.add_argument("--hyp-bin", help="loki_hyp.bin to pack as the 'loki_hyp' subpartition")
    ap.add_argument("--no-display-init", action="store_true",
                    help="patch stock LK display/bootlogo init to return early")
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
             allow_no_patches=args.allow_no_patches,
             stub_path=args.stub,
             sec_cave_path=args.sec_cave,
             sec_bin_path=args.sec_bin,
             no_display=args.no_display_init,
             hyp_bin_path=args.hyp_bin)
        return 0
    except (PackError, MkimgError, patches.PatchVerificationError,
            cert2.Cert2VerificationError) as e:
        print("pack.py: error: %s" % e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
