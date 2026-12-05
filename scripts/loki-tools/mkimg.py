#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/mkimg.py — MediaTek mkimg container parser/serializer and Loki v3 subpartition header.

Real MediaTek composite container layout (lk.img / tee.img):
  - Each subpartition begins with a 512-byte MediaTek mkimg header
    (magic 0x58881688, extended magic 0x58891689, dsize, 32-byte ASCII name,
    load address maddr, alignment), followed by `dsize` payload bytes and
    alignment padding (default 16 bytes).
  - Signed stock subpartitions are immediately followed by `cert1` and `cert2`
    subentries whose parent is the preceding primary subpartition.

Loki subpartitions (`loki` / `lk`, `loki_sec`, `loki_hyp`) carry a 64-byte
Loki header at the start of their payload:
  - magic      u32  0x494B4F4C ("LOKI")
  - version    u32  3
  - build_id   32B  SHA-256 of BUILD_ID (bytes 8..40; must match across set)
  - flags      u32  0
  - payload_off u32 64
  - payload_sz u32  byte length after 64-byte header
  - crc32      u32  IEEE CRC32 of payload bytes
  - reserved   8B   zero
"""
from __future__ import annotations

import hashlib
import struct
import zlib
from dataclasses import dataclass, field

MTK_MAGIC = 0x58881688
MTK_EXT_MAGIC = 0x58891689
MKIMG_HDR_SZ = 512

LOKI_SUBPART_NAME = "loki"
LOKI_SEC_SUBPART_NAME = "loki_sec"
LOKI_HYP_SUBPART_NAME = "loki_hyp"
LOKI_SUBPART_NAMES = (LOKI_SUBPART_NAME, LOKI_SEC_SUBPART_NAME, LOKI_HYP_SUBPART_NAME)

LOKI_SUBPART_MAGIC = 0x494B4F4C  # "LOKI"
LOKI_SUBPART_VERSION = 3
LOKI_HEADER = struct.Struct("<I I 32s I I I I 8x")  # 64 bytes


class MkimgError(Exception):
    pass


def align_up(value: int, align: int) -> int:
    if align <= 1:
        return value
    return (value + align - 1) & ~(align - 1)


def build_mkimg_header(
    name: str,
    dsize: int,
    *,
    align: int = 16,
    maddr: int = 0xFFFFFFFF,
    hdr_ver: int = 1,
) -> bytearray:
    """Build a standard 512-byte extended MediaTek mkimg header."""
    encoded = name.encode("ascii")
    if len(encoded) > 32:
        raise MkimgError("subpartition name too long (>32 B): %r" % name)
    hdr = bytearray(MKIMG_HDR_SZ)
    struct.pack_into("<I", hdr, 0, MTK_MAGIC)
    struct.pack_into("<I", hdr, 4, dsize & 0xFFFFFFFF)
    hdr[8 : 8 + len(encoded)] = encoded
    struct.pack_into("<I", hdr, 40, maddr & 0xFFFFFFFF)
    struct.pack_into("<I", hdr, 48, MTK_EXT_MAGIC)
    struct.pack_into("<II", hdr, 52, MKIMG_HDR_SZ, hdr_ver)
    struct.pack_into("<I", hdr, 68, align)
    struct.pack_into("<I", hdr, 72, (dsize >> 32) & 0xFFFFFFFF)
    struct.pack_into("<I", hdr, 76, (maddr >> 32) & 0xFFFFFFFF)
    return hdr


@dataclass
class Subpartition:
    """Single mkimg entry inside a MediaTek composite image (lk.img / tee.img)."""

    name: str
    offset: int
    dsize: int
    align: int
    header: bytearray
    data: bytearray
    cert1: Subpartition | None = field(default=None, repr=False)
    cert2: Subpartition | None = field(default=None, repr=False)
    is_primary: bool = True

    @property
    def maddr(self) -> int:
        lo = struct.unpack_from("<I", self.header, 40)[0]
        ext = struct.unpack_from("<I", self.header, 48)[0]
        if ext == MTK_EXT_MAGIC:
            hi = struct.unpack_from("<I", self.header, 76)[0]
            return (hi << 32) | lo
        return lo

    def set_name(self, new_name: str) -> None:
        encoded = new_name.encode("ascii")
        if len(encoded) > 32:
            raise MkimgError("subpartition name too long (>32 B): %r" % new_name)
        self.header[8:40] = b"\x00" * 32
        self.header[8 : 8 + len(encoded)] = encoded
        self.name = new_name

    def update_data(self, blob: bytes | bytearray) -> None:
        self.data = bytearray(blob)
        self.dsize = len(self.data)
        struct.pack_into("<I", self.header, 4, self.dsize & 0xFFFFFFFF)
        if struct.unpack_from("<I", self.header, 48)[0] == MTK_EXT_MAGIC:
            struct.pack_into("<I", self.header, 72, (self.dsize >> 32) & 0xFFFFFFFF)

    def hashes(self) -> tuple[bytes, bytes]:
        """Return (sha256(512B header), sha256(16B-padded payload)) per MTK cert2 rules."""
        pad = (-len(self.data)) % 16
        hdr_hash = hashlib.sha256(bytes(self.header)).digest()
        img_hash = hashlib.sha256(bytes(self.data) + b"\x00" * pad).digest()
        return hdr_hash, img_hash


class Container:
    """A parsed MediaTek mkimg container."""

    def __init__(self, entries_or_parts):
        self.subpartitions: list[Subpartition] = []
        primary: Subpartition | None = None
        pos = 0
        for item in entries_or_parts:
            if isinstance(item, Subpartition):
                sp = item
            else:
                name, raw_data = item
                raw_bytes = bytes(raw_data)
                sp = Subpartition(
                    name=name,
                    offset=pos,
                    dsize=len(raw_bytes),
                    align=16,
                    header=build_mkimg_header(name, len(raw_bytes), align=16),
                    data=bytearray(raw_bytes),
                    is_primary=name not in ("cert1", "cert2"),
                )
            if sp.name in ("cert1", "cert2"):
                if primary is not None:
                    setattr(primary, sp.name, sp)
                sp.is_primary = False
            else:
                primary = sp
                sp.is_primary = True
            self.subpartitions.append(sp)
            pos = align_up(pos + MKIMG_HDR_SZ + len(sp.data), sp.align)

    @property
    def entries(self) -> list[tuple[str, bytes]]:
        return [(sp.name, bytes(sp.data)) for sp in self.subpartitions]

    def names(self) -> list[str]:
        return [sp.name for sp in self.subpartitions]

    def find_subpartition(self, name: str) -> Subpartition | None:
        target = name.lower()
        for sp in self.subpartitions:
            if sp.name.lower() == target:
                return sp
        return None

    def find(self, name: str) -> bytes:
        sp = self.find_subpartition(name)
        if sp is None:
            raise MkimgError("subpartition not found: %r" % name)
        return bytes(sp.data)

    def has(self, name: str) -> bool:
        return self.find_subpartition(name) is not None

    def entry_offset(self, name: str) -> int:
        """Return the byte offset of the named subpartition's payload in to_bytes()."""
        pos = 0
        target = name.lower()
        for sp in self.subpartitions:
            if sp.name.lower() == target:
                return pos + MKIMG_HDR_SZ
            pos = align_up(pos + MKIMG_HDR_SZ + len(sp.data), sp.align)
        raise MkimgError("subpartition not found: %r" % name)

    def normalize_list_end(self) -> None:
        """Mark img_list_end=1 only on the final extended-header subpartition."""
        last_idx = len(self.subpartitions) - 1
        for idx, sp in enumerate(self.subpartitions):
            if (
                len(sp.header) >= MKIMG_HDR_SZ
                and struct.unpack_from("<I", sp.header, 48)[0] == MTK_EXT_MAGIC
            ):
                struct.pack_into("<I", sp.header, 64, 1 if idx == last_idx else 0)

    def to_bytes(self) -> bytes:
        self.normalize_list_end()
        out = bytearray()
        for sp in self.subpartitions:
            sp.update_data(sp.data)
            out += sp.header
            out += sp.data
            pad = (-len(out)) % (sp.align or 16)
            out += b"\x00" * pad
        return bytes(out)

    @classmethod
    def parse(cls, blob: bytes) -> "Container":
        if len(blob) < MKIMG_HDR_SZ:
            raise MkimgError("container too small (%d bytes)" % len(blob))
        magic = struct.unpack_from("<I", blob, 0)[0]
        if magic != MTK_MAGIC:
            raise MkimgError("bad container magic: 0x%08x" % magic)

        parts: list[Subpartition] = []
        primary: Subpartition | None = None
        offset = 0
        total_len = len(blob)

        while offset + MKIMG_HDR_SZ <= total_len:
            m = struct.unpack_from("<I", blob, offset)[0]
            if m != MTK_MAGIC:
                break
            header = bytearray(blob[offset : offset + MKIMG_HDR_SZ])
            name = header[8:40].split(b"\x00", 1)[0].decode("ascii", errors="replace").lower()
            dsize_lo = struct.unpack_from("<I", header, 4)[0]
            ext = struct.unpack_from("<I", header, 48)[0]
            if ext == MTK_EXT_MAGIC:
                dsize_hi = struct.unpack_from("<I", header, 72)[0]
                align = struct.unpack_from("<I", header, 68)[0] or 16
            else:
                dsize_hi = 0
                align = 16
            dsize = (dsize_hi << 32) | dsize_lo
            data_start = offset + MKIMG_HDR_SZ
            data_end = data_start + dsize
            if data_end > total_len:
                raise MkimgError(
                    "subpartition %r truncated at 0x%x (needs %d B, image %d B)"
                    % (name, offset, data_end, total_len)
                )
            sp = Subpartition(
                name=name,
                offset=offset,
                dsize=dsize,
                align=align,
                header=header,
                data=bytearray(blob[data_start:data_end]),
            )
            if name in ("cert1", "cert2"):
                if primary is not None:
                    setattr(primary, name, sp)
                sp.is_primary = False
            else:
                primary = sp
                sp.is_primary = True
            parts.append(sp)
            offset = align_up(data_end, align)

        cont = cls.__new__(cls)
        cont.subpartitions = parts
        return cont


def parse_container(blob: bytes) -> Container:
    return Container.parse(blob)


def serialize_container(entries) -> bytes:
    return Container(entries).to_bytes()


def find_subpartition(blob: bytes, name: str) -> bytes:
    return Container.parse(blob).find(name)


def extract_subpartition(blob: bytes, name: str) -> bytes:
    return find_subpartition(blob, name)


def build_id_sha256(build_id: str) -> bytes:
    """The 32-byte build ID stamped into every Loki subpartition."""
    return hashlib.sha256(build_id.encode("utf-8")).digest()


def build_loki_subpart_header(
    build_id: str,
    payload_data: bytes = b"",
    *,
    flags: int = 0,
) -> bytes:
    """64-byte Loki subpartition header for the given build ID and payload."""
    crc = zlib.crc32(payload_data) & 0xFFFFFFFF
    return LOKI_HEADER.pack(
        LOKI_SUBPART_MAGIC,
        LOKI_SUBPART_VERSION,
        build_id_sha256(build_id),
        flags,
        LOKI_HEADER.size,
        len(payload_data),
        crc,
    )


def parse_loki_subpart_full(data: bytes) -> tuple[int, bytes, int, int, int, int]:
    """Return (version, build_id_sha256, flags, payload_off, payload_sz, crc32)."""
    if len(data) < LOKI_HEADER.size:
        raise MkimgError("Loki subpartition too small for a header")
    magic, version, build_id, flags, pay_off, pay_sz, crc = LOKI_HEADER.unpack(
        data[: LOKI_HEADER.size]
    )
    if magic != LOKI_SUBPART_MAGIC:
        raise MkimgError("bad Loki subpartition magic: 0x%08x" % magic)
    return version, build_id, flags, pay_off, pay_sz, crc


def parse_loki_subpart_header(data: bytes) -> tuple[int, bytes]:
    """Return (version, build_id_sha256) for a Loki subpartition payload."""
    version, build_id, _flags, _pay_off, _pay_sz, _crc = parse_loki_subpart_full(data)
    return version, build_id
