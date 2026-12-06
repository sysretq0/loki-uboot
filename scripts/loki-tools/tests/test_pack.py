# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for loki-tools pack.py (`loki` + `loki_sec` subpartition flow)."""

import copy
import struct
import sys
from pathlib import Path

import pytest

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import mkimg
import pack
from arch_enc import encode_bl, encode_hook_call
from mkimg import Container, Subpartition


def _make_board_fixture(base_board: dict) -> dict:
    cfg = copy.deepcopy(base_board)
    cfg["cert"] = {}
    return cfg


def _build_synthetic_stock(cfg: dict) -> bytes:
    hook_caller, hook_stock, hook_cave, cave_size = pack.hook_values(cfg)
    lk_len = (hook_cave - pack.LK_LOAD_VA) + cave_size + 0x1000
    lk_buf = bytearray(lk_len)
    hook_off = hook_caller - pack.LK_LOAD_VA
    lk_buf[hook_off:hook_off + 4] = encode_hook_call("aarch64", hook_caller, hook_stock)

    cave_off, cave_budget, el3_hook_off, el3_stock = pack.el3_values(cfg)
    bl2_len = cave_off + cave_budget + 0x100
    bl2_buf = bytearray(bl2_len)
    bl2_buf[el3_hook_off:el3_hook_off + 4] = encode_bl(el3_hook_off, el3_stock)

    subparts = [
        Subpartition(
            name="lk",
            offset=0,
            dsize=len(lk_buf),
            align=16,
            header=mkimg.build_mkimg_header("lk", len(lk_buf), align=16, maddr=0x50F00000),
            data=lk_buf,
            is_primary=True,
        ),
        Subpartition(
            name="bl2_ext",
            offset=0,
            dsize=len(bl2_buf),
            align=16,
            header=mkimg.build_mkimg_header("bl2_ext", len(bl2_buf), align=16, maddr=0x48200000),
            data=bl2_buf,
            is_primary=True,
        ),
    ]
    Container(subparts).normalize_list_end()
    return bytes(Container(subparts).to_bytes())


def _stub_blob() -> bytes:
    return bytes.fromhex("fd7bbea9") + b"\x00" * 60


def _cave_blob() -> bytes:
    return bytes.fromhex("fd7bbea9") + b"\x00" * 60


def _sec_ext_blob() -> bytes:
    hdr = struct.pack("<IIII", 0x14000004, 0x58334B4C, 0x00020000, 0x00040000)
    return hdr + b"\x1f\x20\x03\xd5" * 16


@pytest.fixture
def pack_env(tmp_path, monkeypatch):
    real_cfg = pack.load_board("advan_x1")
    fixture_cfg = _make_board_fixture(real_cfg)
    monkeypatch.setattr(pack, "load_board", lambda _board: fixture_cfg)

    stock_path = tmp_path / "lk_stock.img"
    stock_path.write_bytes(_build_synthetic_stock(fixture_cfg))

    uboot_path = tmp_path / "u-boot.bin"
    uboot_path.write_bytes(b"UBOOT_TEST_PAYLOAD" * 64)

    stub_path = tmp_path / "loki-stub.bin"
    stub_path.write_bytes(_stub_blob())

    cave_path = tmp_path / "bl2_ext_cave.bin"
    cave_path.write_bytes(_cave_blob())

    sec_path = tmp_path / "el3_ext.bin"
    sec_path.write_bytes(_sec_ext_blob())

    out_path = tmp_path / "lk_loki.img"
    return {
        "cfg": fixture_cfg,
        "stock": str(stock_path),
        "uboot": str(uboot_path),
        "stub": str(stub_path),
        "cave": str(cave_path),
        "sec": str(sec_path),
        "out": str(out_path),
    }


def test_pack_and_verify_with_loki_sec(pack_env):
    pack.pack(
        "advan_x1",
        pack_env["stock"],
        pack_env["out"],
        pack_env["uboot"],
        allow_no_cert=True,
        allow_no_patches=True,
        stub_path=pack_env["stub"],
        sec_cave_path=pack_env["cave"],
        sec_bin_path=pack_env["sec"],
    )
    assert pack.verify("advan_x1", pack_env["out"]) is True

    cont = Container.parse(Path(pack_env["out"]).read_bytes())
    assert "loki" in cont.names()
    assert "loki_sec" in cont.names()
    loki_sp = mkimg.parse_loki_subpart_full(cont.find("loki"))
    sec_sp = mkimg.parse_loki_subpart_full(cont.find("loki_sec"))
    assert loki_sp[1] == sec_sp[1]
    assert cont.find_subpartition("loki_sec").maddr == 0x48300000


def test_verify_rejects_missing_loki_sec_when_hook_installed(pack_env):
    pack.pack(
        "advan_x1",
        pack_env["stock"],
        pack_env["out"],
        pack_env["uboot"],
        allow_no_cert=True,
        allow_no_patches=True,
        stub_path=pack_env["stub"],
        sec_cave_path=pack_env["cave"],
        sec_bin_path=pack_env["sec"],
    )
    cont = Container.parse(Path(pack_env["out"]).read_bytes())
    without_sec = [sp for sp in cont.subpartitions if sp.name != "loki_sec"]
    Container(without_sec).normalize_list_end()
    blob = Container(without_sec).to_bytes()
    blob += b"\x00" * (pack.parse_int(pack_env["cfg"]["container_size"]) - len(blob))
    Path(pack_env["out"]).write_bytes(blob)

    with pytest.raises(pack.PackError, match="missing 'loki_sec'"):
        pack.verify("advan_x1", pack_env["out"])


def test_verify_rejects_build_id_mismatch(pack_env):
    pack.pack(
        "advan_x1",
        pack_env["stock"],
        pack_env["out"],
        pack_env["uboot"],
        allow_no_cert=True,
        allow_no_patches=True,
        stub_path=pack_env["stub"],
        sec_cave_path=pack_env["cave"],
        sec_bin_path=pack_env["sec"],
    )
    cont = Container.parse(Path(pack_env["out"]).read_bytes())
    sec_sp = cont.find_subpartition("loki_sec")
    sec_sp.data[8] ^= 0xFF
    blob = Container(cont.subpartitions).to_bytes()
    blob += b"\x00" * (pack.parse_int(pack_env["cfg"]["container_size"]) - len(blob))
    Path(pack_env["out"]).write_bytes(blob)

    with pytest.raises(pack.PackError, match="build_id mismatch"):
        pack.verify("advan_x1", pack_env["out"])


def test_verify_rejects_crc32_mismatch(pack_env):
    pack.pack(
        "advan_x1",
        pack_env["stock"],
        pack_env["out"],
        pack_env["uboot"],
        allow_no_cert=True,
        allow_no_patches=True,
        stub_path=pack_env["stub"],
        sec_cave_path=pack_env["cave"],
        sec_bin_path=pack_env["sec"],
    )
    cont = Container.parse(Path(pack_env["out"]).read_bytes())
    sec_sp = cont.find_subpartition("loki_sec")
    sec_sp.data[64 + 16] ^= 0x01
    blob = Container(cont.subpartitions).to_bytes()
    blob += b"\x00" * (pack.parse_int(pack_env["cfg"]["container_size"]) - len(blob))
    Path(pack_env["out"]).write_bytes(blob)

    with pytest.raises(pack.PackError, match="CRC32 mismatch"):
        pack.verify("advan_x1", pack_env["out"])


def test_pack_rejects_bad_sec_magic(pack_env, tmp_path):
    bad_sec = tmp_path / "bad_sec.bin"
    bad_sec.write_bytes(b"\x00" * 32)
    with pytest.raises(pack.PackError, match="LK3X"):
        pack.pack(
            "advan_x1",
            pack_env["stock"],
            pack_env["out"],
            pack_env["uboot"],
            allow_no_cert=True,
            allow_no_patches=True,
            stub_path=pack_env["stub"],
            sec_cave_path=pack_env["cave"],
            sec_bin_path=str(bad_sec),
        )


def test_pack_and_verify_without_sec(pack_env):
    pack.pack(
        "advan_x1",
        pack_env["stock"],
        pack_env["out"],
        pack_env["uboot"],
        allow_no_cert=True,
        allow_no_patches=True,
        stub_path=pack_env["stub"],
    )
    assert pack.verify("advan_x1", pack_env["out"]) is True
    cont = Container.parse(Path(pack_env["out"]).read_bytes())
    assert "loki_sec" not in cont.names()
