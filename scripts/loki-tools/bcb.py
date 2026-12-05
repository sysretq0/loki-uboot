#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/loki-tools/bcb.py — Portable parser for the Android misc BCB.

Portable means: no LK, no device, no addresses. Only the Android
bootloader_message format, from U-Boot's
include/android_bootloader_message.h, which is AOSP
bootable/recovery bootloader_message.h.

Layout of the misc partition:
  0     - 2048  bootloader_message: command, status, recovery, stage
  2048  - 2080  slot_suffix[32], in bootloader_message_ab
              Usually a bootloader_control struct lives here:
                slot_suffix[4]  "_a" or "_b", NUL padded
                magic u32       0x42414342, "BCAB"
                version u8      1
                nb_slot u8      2, in bits 0-2, recovery tries in 3-5
                reserved0[2]
                slot_info[4]    2 bytes each, bitfields
                reserved1[8]
                crc32_le u32    CRC32 of the first 28 bytes
  2080  - 2208  update_channel[128]

The active slot is slot_suffix, NOT the priority in slot_info.
Stock LK's get_suffix returns that string. On the Advan X1
phone, 2026-12-05, misc gave slot_suffix "_b", magic
0x42414342, version 1, nb_slot 2, CRC valid. The priority
in slot_info said A higher than B, so priority alone would
have picked the wrong slot. Trust slot_suffix.

Usage:
  bcb.py <misc.img>            print BCB, slot, CRC check
  bcb.py --slot <misc.img>     print only the slot, e.g. _b
Exit 1 if the BCB is missing or corrupt.
"""
import struct
import sys
import zlib

BOOT_CTRL_MAGIC = 0x42414342
SLOT_SUFFIX_OFFSET = 2048
SLOT_SUFFIX_SIZE = 32


class BcbError(Exception):
    pass


def parse_bcb(data):
    if len(data) < 4096:
        raise BcbError("misc image is %d bytes, need at least 4096" % len(data))
    msg = data[0:2048]
    field = data[SLOT_SUFFIX_OFFSET:SLOT_SUFFIX_OFFSET + SLOT_SUFFIX_SIZE]

    def cstr(b):
        return b.split(b"\x00")[0].decode(errors="replace")

    out = {
        "command": cstr(msg[0:32]),
        "status": cstr(msg[32:64]),
        "recovery": cstr(msg[64:832]),
        "stage": cstr(msg[832:864]),
        "slot_suffix_raw": field,
        "slot_suffix": cstr(field),
        "update_channel": cstr(data[2080:2208]),
        "bootloader_control": None,
    }
    suffix, magic, version = struct.unpack_from("<4sIB", field, 0)
    if magic == BOOT_CTRL_MAGIC:
        nb = field[9]
        slots = []
        for i in range(4):
            v = struct.unpack_from("<H", field, 12 + i * 2)[0]
            slots.append({
                "priority": v & 0x0F,
                "tries_remaining": (v >> 4) & 0x07,
                "successful_boot": (v >> 7) & 0x01,
                "verity_corrupted": (v >> 8) & 0x01,
            })
        crc_stored = struct.unpack_from("<I", field, 28)[0]
        crc_calc = zlib.crc32(field[:28]) & 0xFFFFFFFF
        out["bootloader_control"] = {
            "slot_suffix": suffix.split(b"\x00")[0].decode(errors="replace"),
            "magic": magic,
            "version": version,
            "nb_slot": nb & 0x07,
            "recovery_tries_remaining": (nb >> 3) & 0x07,
            "slot_info": slots,
            "crc32_le": crc_stored,
            "crc32_ok": crc_stored == crc_calc,
        }
    return out


def active_slot(data):
    """Return the active slot suffix, e.g. '_b', or raise BcbError."""
    bcb = parse_bcb(data)
    bc = bcb["bootloader_control"]
    if bc is None:
        raise BcbError("no bootloader_control in BCB "
                       "(magic is not 0x%08x)" % BOOT_CTRL_MAGIC)
    if not bc["crc32_ok"]:
        raise BcbError("bootloader_control CRC32 mismatch "
                       "(stored 0x%08x)" % bc["crc32_le"])
    suffix = bc["slot_suffix"]
    if suffix not in ("_a", "_b", "_c", "_d"):
        raise BcbError("bad slot_suffix %r in BCB" % suffix)
    return suffix


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    slot_only = False
    if argv and argv[0] == "--slot":
        slot_only = True
        argv = argv[1:]
    if len(argv) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    with open(argv[0], "rb") as f:
        data = f.read()
    try:
        bcb = parse_bcb(data)
        slot = active_slot(data)
    except BcbError as e:
        print("bcb.py: error: %s" % e, file=sys.stderr)
        return 1
    if slot_only:
        print(slot)
        return 0
    print("command: %r" % bcb["command"])
    print("status: %r" % bcb["status"])
    print("recovery: %r" % bcb["recovery"])
    print("stage: %r" % bcb["stage"])
    print("slot_suffix: %r" % bcb["slot_suffix"])
    bc = bcb["bootloader_control"]
    if bc:
        print("bootloader_control: magic 0x%08x version %d nb_slot %d "
              "recovery_tries %d crc32_ok %s"
              % (bc["magic"], bc["version"], bc["nb_slot"],
                 bc["recovery_tries_remaining"], bc["crc32_ok"]))
        for i, s in enumerate(bc["slot_info"]):
            print("  slot %d: priority %d tries %d successful %d "
                  "verity_corrupted %d"
                  % (i, s["priority"], s["tries_remaining"],
                     s["successful_boot"], s["verity_corrupted"]))
    print("active slot: %s" % slot)
    return 0


if __name__ == "__main__":
    sys.exit(main())
