"""Tests for the Realtek firmware parser."""

from __future__ import annotations

import struct

import pytest

from esphome.components.usb_bluetooth import realtek

PROJECT_8761 = 14  # project id of the RTL8761 family -> lmp_subver 0x8761


def _tail(project: int = PROJECT_8761) -> bytes:
    # Instructions are read backwards from before the extension signature: (data, length, opcode)
    return bytes((project, 1, 0)) + realtek.EXTENSION_SIG


def make_v1(patches: list[tuple[int, bytes]], fw_version: int = 0x12345678) -> bytes:
    """An epatch v1 file with (chip id, patch) entries."""
    count = len(patches)
    table_end = realtek.EPATCH_HEADER_LEN + 8 * count
    offsets = []
    body = b""
    for _, data in patches:
        offsets.append(table_end + len(body))
        body += data
    out = realtek.EPATCH_SIGNATURE + struct.pack("<IH", fw_version, count)
    out += struct.pack(f"<{count}H", *(c for c, _ in patches))
    out += struct.pack(f"<{count}H", *(len(d) for _, d in patches))
    out += struct.pack(f"<{count}I", *offsets)
    return out + body + _tail()


def make_v2(sections: list[tuple[int, list[tuple[int, int, bytes]]]]) -> bytes:
    """An epatch v2 file with (opcode, [(eco, prio, data)]) sections."""
    out = realtek.EPATCH_SIGNATURE_V2 + bytes(8) + struct.pack("<I", len(sections))
    for opcode, subs in sections:
        section = struct.pack("<HH", len(subs), 0)
        for eco, prio, data in subs:
            section += struct.pack("<BBHI", eco, prio, 0, len(data)) + data
        out += struct.pack("<II", opcode, len(section)) + section
    return out + _tail()


def make_config(payload: bytes = b"\x01\x02\x03") -> bytes:
    return struct.pack("<IH", realtek.CONFIG_MAGIC, len(payload)) + payload


# --- epatch v1 ---


def test_v1_patch_per_rom_version() -> None:
    images, lmp, hci_rev = realtek.images(
        make_v1([(1, b"AAAA0000"), (2, b"BBBB1111")]), None
    )
    assert lmp == 0x8761
    assert hci_rev == 0xB  # project 14, RTL8761B
    # Chip id N is for ROM version N - 1, and the last four bytes become the firmware version
    assert images == {
        0: b"AAAA" + struct.pack("<I", 0x12345678),
        1: b"BBBB" + struct.pack("<I", 0x12345678),
    }


def test_v1_config_is_appended() -> None:
    config = make_config()
    images, _, _ = realtek.images(make_v1([(1, b"AAAA0000")]), config)
    assert images[0].endswith(config)


@pytest.mark.parametrize("chip_id", [0, 257])
def test_v1_rejects_chip_id_out_of_range(chip_id: int) -> None:
    with pytest.raises(realtek.NotFirmware, match="chip id"):
        realtek.images(make_v1([(chip_id, b"AAAA0000")]), None)


def test_v1_first_patch_for_a_chip_id_wins() -> None:
    images, _, _ = realtek.images(make_v1([(1, b"AAAA0000"), (1, b"BBBB0000")]), None)
    assert images[0].startswith(b"AAAA")


@pytest.mark.parametrize(
    ("offset", "length"),
    [
        (None, 0x7FFF),  # past the end of the file
        (None, 9),  # into the extension instructions
        (None, 12),  # into the extension signature
        (0, None),  # the header
        (realtek.EPATCH_HEADER_LEN + 4, None),  # the patch table
    ],
)
def test_v1_rejects_patch_outside_its_area(
    offset: int | None, length: int | None
) -> None:
    fw = bytearray(make_v1([(1, b"AAAA0000")]))
    # One patch: chip id, length and offset tables of 2, 2 and 4 bytes after the header
    if length is not None:
        struct.pack_into("<H", fw, realtek.EPATCH_HEADER_LEN + 2, length)
    if offset is not None:
        struct.pack_into("<I", fw, realtek.EPATCH_HEADER_LEN + 4, offset)
    with pytest.raises(realtek.NotFirmware, match="does not fit"):
        realtek.images(bytes(fw), None)


def test_v1_rejects_a_file_without_patches() -> None:
    with pytest.raises(realtek.NotFirmware, match="no patches"):
        realtek.images(make_v1([]), None)


def test_v1_rejects_a_patch_table_past_the_end() -> None:
    fw = bytearray(make_v1([(1, b"AAAA0000")]))
    struct.pack_into("<H", fw, 12, 1000)  # the number of patches
    with pytest.raises(realtek.NotFirmware, match="patch table"):
        realtek.images(bytes(fw), None)


def test_v1_rejects_a_patch_shorter_than_the_version_it_gets() -> None:
    with pytest.raises(realtek.NotFirmware, match="does not fit"):
        realtek.images(make_v1([(1, b"AAA")]), None)


# --- epatch v2 ---


def test_v2_subsections_in_prio_order() -> None:
    fw = make_v2(
        [
            (realtek.PATCH_SNIPPETS, [(2, 5, b"late"), (2, 1, b"early")]),
            (realtek.PATCH_DUMMY_HEADER, [(3, 0, b"other")]),
        ]
    )
    images, lmp, hci_rev = realtek.images(fw, None)
    assert lmp == 0x8761
    assert hci_rev == 0xB  # project 14, RTL8761B
    assert images == {1: b"earlylate", 2: b"other"}


def test_v2_rejects_truncated_subsection() -> None:
    fw = bytearray(make_v2([(realtek.PATCH_SNIPPETS, [(2, 0, b"data")])]))
    # The subsection length field: header (20), section header (8), subsection count (4), eco/prio/cb (4)
    struct.pack_into("<I", fw, 20 + 8 + 4 + 4, 1000)
    with pytest.raises(realtek.NotFirmware, match="subsection"):
        realtek.images(bytes(fw), None)


def test_v2_rejects_truncated_section() -> None:
    fw = bytearray(make_v2([(realtek.PATCH_SNIPPETS, [(2, 0, b"data")])]))
    struct.pack_into("<I", fw, 20 + 4, 1000)  # the section length
    with pytest.raises(realtek.NotFirmware, match="section runs past"):
        realtek.images(bytes(fw), None)


def test_v2_rejects_security_headers() -> None:
    fw = make_v2([(realtek.PATCH_SECURITY_HEADER, [(1, 0, b"key")])])
    with pytest.raises(realtek.NotFirmware, match="security"):
        realtek.images(fw, None)


def test_v2_config_is_appended_to_every_patch() -> None:
    config = make_config()
    fw = make_v2([(realtek.PATCH_SNIPPETS, [(1, 0, b"one"), (2, 0, b"two")])])
    images, _, _ = realtek.images(fw, config)
    assert images == {0: b"one" + config, 1: b"two" + config}


def test_v2_skips_unknown_sections_and_empty_security_headers() -> None:
    fw = make_v2(
        [
            (0x99, [(1, 0, b"unknown")]),
            (realtek.PATCH_SECURITY_HEADER, []),
            (realtek.PATCH_SNIPPETS, [(1, 0, b"patch")]),
        ]
    )
    images, _, _ = realtek.images(fw, None)
    assert images == {0: b"patch"}


@pytest.mark.parametrize(
    "sections",
    [
        [],
        # eco 0 is for no ROM version
        [(realtek.PATCH_SNIPPETS, [(0, 0, b"data")])],
        [(realtek.PATCH_SNIPPETS, [(1, 0, b"")])],
    ],
)
def test_v2_rejects_a_file_without_patches(
    sections: list[tuple[int, list[tuple[int, int, bytes]]]],
) -> None:
    with pytest.raises(realtek.NotFirmware, match="no patches"):
        realtek.images(make_v2(sections), None)


def test_v2_rejects_a_missing_section_header() -> None:
    fw = bytearray(make_v2([(realtek.PATCH_SNIPPETS, [(2, 0, b"data")])]))
    struct.pack_into("<I", fw, 16, 2)  # the number of sections
    with pytest.raises(realtek.NotFirmware, match="section header"):
        realtek.images(bytes(fw), None)


@pytest.mark.parametrize(
    ("section", "match"),
    [
        (b"\x01", "section header"),
        (struct.pack("<HH", 1, 0) + b"\x01", "subsection header"),
    ],
)
def test_v2_rejects_a_section_cut_short(section: bytes, match: str) -> None:
    fw = realtek.EPATCH_SIGNATURE_V2 + bytes(8) + struct.pack("<I", 1)
    fw += struct.pack("<II", realtek.PATCH_SNIPPETS, len(section)) + section + _tail()
    with pytest.raises(realtek.NotFirmware, match=match):
        realtek.images(fw, None)


# --- general checks ---


@pytest.mark.parametrize(
    ("data", "match"),
    [
        (b"short", "too short"),
        (b"NotAFirmwareFile", "signature"),
    ],
)
def test_rejects_non_firmware(data: bytes, match: str) -> None:
    with pytest.raises(realtek.NotFirmware, match=match):
        realtek.images(data, None)


def test_rejects_truncated_file() -> None:
    with pytest.raises(realtek.NotFirmware, match="extension signature"):
        realtek.images(make_v1([(1, b"AAAA0000")])[:-1], None)


def test_rejects_a_header_without_instructions() -> None:
    fw = realtek.EPATCH_SIGNATURE + bytes(1) + realtek.EXTENSION_SIG
    with pytest.raises(realtek.NotFirmware, match="too short"):
        realtek.images(fw, None)


@pytest.mark.parametrize(
    ("instructions", "match"),
    [
        # (data, length, opcode), read backwards from the extension signature
        (bytes((0, 0, 5)), "length 0"),
        (bytes((0, 0, 0xFF)), "no project id"),
        # An instruction that is skipped, with nothing before it
        (bytes((0, 200, 5)), "no project id"),
    ],
)
def test_rejects_a_file_without_a_project_id(instructions: bytes, match: str) -> None:
    fw = make_v1([(1, b"AAAA0000")])[: -len(_tail())]
    with pytest.raises(realtek.NotFirmware, match=match):
        realtek.images(fw + instructions + realtek.EXTENSION_SIG, None)


def test_instructions_before_the_project_id_are_skipped() -> None:
    fw = make_v1([(1, b"AAAA0000")])[: -len(_tail())]
    # Read backwards: first a two byte instruction, then the project id
    tail = bytes((PROJECT_8761, 1, 0)) + bytes((0xAA, 0xBB)) + bytes((0, 2, 5))
    images, lmp, hci_rev = realtek.images(fw + tail + realtek.EXTENSION_SIG, None)
    assert lmp == 0x8761
    assert hci_rev == 0xB  # project 14, RTL8761B
    assert images[0].startswith(b"AAAA")


def test_rejects_unknown_project() -> None:
    fw = make_v1([(1, b"AAAA0000")])
    fw = fw[: -len(realtek.EXTENSION_SIG) - 3] + _tail(project=99)
    with pytest.raises(realtek.NotFirmware, match="unknown project id 99"):
        realtek.images(fw, None)


def test_rejects_empty_config() -> None:
    with pytest.raises(realtek.NotFirmware, match="config file too short"):
        realtek.images(make_v1([(1, b"AAAA0000")]), b"")


@pytest.mark.parametrize(
    "config",
    [
        b"\x00" * 8,  # no magic
        make_config()[:-1],  # shorter than its length field
        make_config() + b"\x00",  # longer than its length field
    ],
)
def test_rejects_bad_config(config: bytes) -> None:
    with pytest.raises(realtek.NotFirmware, match="not a Realtek config file"):
        realtek.images(make_v1([(1, b"AAAA0000")]), config)


def test_every_checked_project_has_a_lmp_subversion() -> None:
    assert set(realtek.PROJECT_ID_HCI_REV) <= set(realtek.PROJECT_ID_LMP)
