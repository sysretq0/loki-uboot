"""Architecture-specific branch instruction encoders and decoders."""

from __future__ import annotations

import struct


class EncodingError(ValueError):
    """Raised when a branch target cannot be encoded or decoded."""


def _check_align(val: int, align: int, what: str) -> None:
    if val & (align - 1):
        raise EncodingError(f"{what} (0x{val:x}) is not {align}-byte aligned")


def _sign_extend(val: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    if val & sign:
        return val - (1 << bits)
    return val


def encode_b(from_va: int, to_va: int) -> bytes:
    """Encode an AArch64 B <imm26> instruction as 4 little-endian bytes."""
    diff = to_va - from_va
    _check_align(diff, 4, "AArch64 B offset")
    if not (-(1 << 27) <= diff < (1 << 27)):
        raise EncodingError(f"AArch64 B target out of +-128 MiB range: 0x{diff:x}")
    insn = 0x14000000 | ((diff >> 2) & 0x03FFFFFF)
    return struct.pack("<I", insn)


def encode_adrp_add(caller_va: int, target_va: int, rd: int = 0) -> bytes:
    """Encode AArch64 `adrp Xd, page(target); add Xd, Xd, #lo12(target)`."""
    if not (0 <= rd <= 30):
        raise EncodingError(f"AArch64 ADRP+ADD destination register out of range: X{rd}")
    page_diff = ((target_va & ~0xFFF) - (caller_va & ~0xFFF)) >> 12
    if not (-(1 << 20) <= page_diff < (1 << 20)):
        raise EncodingError(f"AArch64 ADRP target out of +-4 GiB range: 0x{caller_va:x} -> 0x{target_va:x}")
    immlo = page_diff & 0x3
    immhi = (page_diff >> 2) & 0x7FFFF
    adrp = 0x90000000 | (immlo << 29) | (immhi << 5) | rd
    add = 0x91000000 | ((target_va & 0xFFF) << 10) | (rd << 5) | rd
    return struct.pack("<II", adrp, add)


def decode_b(raw: bytes, from_va: int) -> int:
    """Decode an AArch64 B instruction back to its target VA."""
    (insn,) = struct.unpack("<I", raw[:4])
    if (insn & 0xFC000000) != 0x14000000:
        raise EncodingError(f"not an AArch64 B instruction: 0x{insn:08x}")
    imm26 = _sign_extend(insn & 0x03FFFFFF, 26)
    return from_va + (imm26 << 2)


def encode_bl(from_va: int, to_va: int) -> bytes:
    """Encode an AArch64 BL <imm26> instruction as 4 little-endian bytes."""
    diff = to_va - from_va
    _check_align(diff, 4, "AArch64 BL offset")
    if not (-(1 << 27) <= diff < (1 << 27)):
        raise EncodingError(f"AArch64 BL target out of +-128 MiB range: 0x{diff:x}")
    insn = 0x94000000 | ((diff >> 2) & 0x03FFFFFF)
    return struct.pack("<I", insn)


def decode_bl(raw: bytes, from_va: int) -> int:
    """Decode an AArch64 BL instruction back to its target VA."""
    (insn,) = struct.unpack("<I", raw[:4])
    if (insn & 0xFC000000) != 0x94000000:
        raise EncodingError(f"not an AArch64 BL instruction: 0x{insn:08x}")
    imm26 = _sign_extend(insn & 0x03FFFFFF, 26)
    return from_va + (imm26 << 2)


def encode_arm_b(from_va: int, to_va: int) -> bytes:
    """Encode an AArch32 ARM-mode unconditional B instruction."""
    diff = to_va - (from_va + 8)
    _check_align(diff, 4, "ARM B offset")
    if not (-(1 << 25) <= diff < (1 << 25)):
        raise EncodingError(f"ARM B target out of +-32 MiB range: 0x{diff:x}")
    insn = 0xEA000000 | ((diff >> 2) & 0x00FFFFFF)
    return struct.pack("<I", insn)


def decode_arm_b(raw: bytes, from_va: int) -> int:
    """Decode an AArch32 ARM-mode unconditional B instruction."""
    (insn,) = struct.unpack("<I", raw[:4])
    if (insn & 0xFF000000) != 0xEA000000:
        raise EncodingError(f"not an ARM B instruction: 0x{insn:08x}")
    imm24 = _sign_extend(insn & 0x00FFFFFF, 24)
    return from_va + 8 + (imm24 << 2)


def encode_arm_bl(from_va: int, to_va: int) -> bytes:
    """Encode an AArch32 ARM-mode BL instruction."""
    diff = to_va - (from_va + 8)
    _check_align(diff, 4, "ARM BL offset")
    if not (-(1 << 25) <= diff < (1 << 25)):
        raise EncodingError(f"ARM BL target out of +-32 MiB range: 0x{diff:x}")
    insn = 0xEB000000 | ((diff >> 2) & 0x00FFFFFF)
    return struct.pack("<I", insn)


def decode_arm_bl(raw: bytes, from_va: int) -> int:
    """Decode an AArch32 ARM-mode BL instruction."""
    (insn,) = struct.unpack("<I", raw[:4])
    if (insn & 0xFF000000) != 0xEB000000:
        raise EncodingError(f"not an ARM BL instruction: 0x{insn:08x}")
    imm24 = _sign_extend(insn & 0x00FFFFFF, 24)
    return from_va + 8 + (imm24 << 2)


def encode_arm_blx_imm(from_va: int, to_va: int) -> bytes:
    """Encode an AArch32 ARM-mode BLX <label> (ARM -> Thumb)."""
    diff = to_va - (from_va + 8)
    _check_align(diff, 2, "ARM BLX offset")
    if not (-(1 << 25) <= diff < (1 << 25)):
        raise EncodingError(f"ARM BLX target out of +-32 MiB range: 0x{diff:x}")
    h = (diff >> 1) & 1
    imm24 = (diff >> 2) & 0x00FFFFFF
    insn = 0xFA000000 | (h << 24) | imm24
    return struct.pack("<I", insn)


def decode_arm_blx_imm(raw: bytes, from_va: int) -> int:
    """Decode an AArch32 ARM-mode BLX <label> instruction."""
    (insn,) = struct.unpack("<I", raw[:4])
    if (insn & 0xFE000000) != 0xFA000000:
        raise EncodingError(f"not an ARM BLX(imm) instruction: 0x{insn:08x}")
    h = (insn >> 24) & 1
    imm24 = _sign_extend(insn & 0x00FFFFFF, 24)
    return from_va + 8 + (imm24 << 2) + (h << 1)


def encode_thumb32_bl(from_va: int, to_va: int) -> bytes:
    """Encode a Thumb-2 32-bit BL instruction (Thumb -> Thumb)."""
    diff = to_va - (from_va + 4)
    _check_align(diff, 2, "Thumb-2 BL offset")
    if not (-(1 << 24) <= diff < (1 << 24)):
        raise EncodingError(f"Thumb-2 BL target out of +-16 MiB range: 0x{diff:x}")
    s = (diff >> 24) & 1
    i1 = (diff >> 23) & 1
    i2 = (diff >> 22) & 1
    j1 = (~(i1 ^ s)) & 1
    j2 = (~(i2 ^ s)) & 1
    imm10 = (diff >> 12) & 0x3FF
    imm11 = (diff >> 1) & 0x7FF
    hw1 = 0xF000 | (s << 10) | imm10
    hw2 = 0xD000 | (j1 << 13) | (j2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def encode_thumb32_blx(from_va: int, to_va: int) -> bytes:
    """Encode a Thumb-2 32-bit BLX <label> instruction (Thumb -> ARM)."""
    pc = (from_va + 4) & ~3
    diff = to_va - pc
    _check_align(diff, 4, "Thumb-2 BLX target")
    if not (-(1 << 24) <= diff < (1 << 24)):
        raise EncodingError(f"Thumb-2 BLX target out of +-16 MiB range: 0x{diff:x}")
    s = (diff >> 24) & 1
    i1 = (diff >> 23) & 1
    i2 = (diff >> 22) & 1
    j1 = (~(i1 ^ s)) & 1
    j2 = (~(i2 ^ s)) & 1
    imm10 = (diff >> 12) & 0x3FF
    imm11 = (diff >> 1) & 0x7FE
    hw1 = 0xF000 | (s << 10) | imm10
    hw2 = 0xC000 | (j1 << 13) | (j2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def decode_thumb32_bl(raw: bytes, from_va: int) -> tuple[int, str]:
    """Decode a Thumb-2 32-bit BL/BLX instruction to (target_va, target_isa)."""
    hw1, hw2 = struct.unpack("<HH", raw[:4])
    if (hw1 & 0xF800) != 0xF000 or (hw2 & 0xC000) != 0xC000:
        raise EncodingError(f"not a Thumb-2 BL/BLX instruction: 0x{hw1:04x} 0x{hw2:04x}")
    if (hw2 & 0x5000) not in (0x4000, 0x5000):
        raise EncodingError(f"not a Thumb-2 BL/BLX instruction: 0x{hw1:04x} 0x{hw2:04x}")
    s = (hw1 >> 10) & 1
    j1 = (hw2 >> 13) & 1
    j2 = (hw2 >> 11) & 1
    i1 = (~(j1 ^ s)) & 1
    i2 = (~(j2 ^ s)) & 1
    imm10 = hw1 & 0x3FF
    imm11 = hw2 & 0x7FF
    raw_off = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1)
    diff = _sign_extend(raw_off, 25)
    is_bl = bool(hw2 & 0x1000)
    if is_bl:
        return from_va + 4 + diff, "thumb"
    pc = (from_va + 4) & ~3
    return pc + diff, "arm"


def encode_hook_call(
    arch: str,
    from_va: int,
    to_va: int,
    isa: str | None = None,
    target_isa: str | None = None,
) -> bytes:
    """Encode a 4-byte subroutine call hook for AArch64 or AArch32."""
    if arch == "aarch64":
        return encode_bl(from_va, to_va)
    if arch != "aarch32":
        raise EncodingError(f"unsupported arch: {arch}")
    src_isa = isa or "arm"
    dst_isa = target_isa or src_isa
    if src_isa == "thumb" and dst_isa == "thumb":
        return encode_thumb32_bl(from_va, to_va)
    if src_isa == "thumb" and dst_isa == "arm":
        return encode_thumb32_blx(from_va, to_va)
    if src_isa == "arm" and dst_isa == "arm":
        return encode_arm_bl(from_va, to_va)
    if src_isa == "arm" and dst_isa == "thumb":
        return encode_arm_blx_imm(from_va, to_va)
    raise EncodingError(f"unsupported AArch32 ISA pair: {src_isa} -> {dst_isa}")


def encode_uncond_branch(arch: str, from_va: int, to_va: int) -> bytes:
    """Encode an unconditional 4-byte branch (AArch64 B or ARM B)."""
    if arch == "aarch64":
        return encode_b(from_va, to_va)
    if arch == "aarch32":
        return encode_arm_b(from_va, to_va)
    raise EncodingError(f"unsupported arch: {arch}")
