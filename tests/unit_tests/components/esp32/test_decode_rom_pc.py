"""Tests for decoding crash addresses that point into the chip's mask ROM."""

from __future__ import annotations

from collections.abc import Generator
import logging
from pathlib import Path
import struct
from unittest.mock import MagicMock, patch

import pytest

from esphome.components.esp32 import _decode_pc
from esphome.const import KEY_ESP32, KEY_VARIANT, Toolchain
from esphome.core import CORE
from esphome.espidf import elf32, toolchain as idf_toolchain

ADDR2LINE = Path("/toolchain/riscv32-esp-elf-addr2line")
SHF_WRITE = 0x1

# Section layout of esp32c6_rev0_rom.elf: ROM code, and SRAM the app reuses
ROM_CODE = (0x40000000, 0x42196, elf32.SHF_ALLOC | elf32.SHF_EXECINSTR)
ROM_SHARED_BUFS = (0x4086AD08, 0x13908, elf32.SHF_ALLOC | SHF_WRITE)
ROM_ELF = object()  # a well-formed ROM ELF with the sections above
NOT_FOUND = "0x40020878: ?? ??:0\n"


def _write_elf(path: Path, sections: list[tuple[int, int, int]]) -> None:
    """Write an ELF32 LE file with a section header table and no contents."""
    header = b"\x7fELF\x01\x01\x01" + bytes(9)
    # e_type .. e_shentsize, then e_shnum and e_shstrndx
    header += struct.pack("<HHIIIIIHHHH", 2, 0xF3, 1, 0, 0, 52, 0, 52, 0, 0, 40)
    header += struct.pack("<HH", len(sections) + 1, 0)
    shdrs = bytes(40)  # SHN_UNDEF
    for addr, size, flags in sections:
        sh_type = 8 if flags & SHF_WRITE else 1  # SHT_NOBITS data, SHT_PROGBITS code
        shdrs += struct.pack("<10I", 0, sh_type, flags, addr, 0, size, 0, 0, 4, 0)
    path.write_bytes(header + shdrs)


def _elf_name(command: list[str]) -> str:
    return Path(command[command.index("-e") + 1]).name


@pytest.fixture
def native_build(tmp_path: Path) -> Generator[Path]:
    """A native ESP-IDF build with a firmware ELF and an esp-rom-elfs directory."""
    firmware_elf = tmp_path / "firmware.elf"
    firmware_elf.write_bytes(b"")
    rom_elf_dir = tmp_path / "esp-rom-elfs" / str(idf_toolchain.MIN_ROM_ELFS_VERSION)
    rom_elf_dir.mkdir(parents=True)
    CORE.toolchain = Toolchain.ESP_IDF
    with (
        patch.object(idf_toolchain, "get_addr2line_path", return_value=ADDR2LINE),
        patch.object(idf_toolchain, "get_elf_path", return_value=firmware_elf),
        patch.object(
            idf_toolchain,
            "_get_idf_env",
            return_value={"ESP_ROM_ELF_DIR": str(rom_elf_dir)},
        ),
    ):
        yield rom_elf_dir
    elf32.code_ranges.cache_clear()


@pytest.mark.parametrize(
    ("variant", "rom_elfs", "outputs", "addr", "decoded", "elfs_run"),
    [
        pytest.param(
            "ESP32C6",
            # Another chip's ROM is never consulted
            {"esp32c6_rev0_rom.elf": ROM_ELF, "esp32c61_rev100_rom.elf": ROM_ELF},
            {
                "firmware.elf": NOT_FOUND,
                "esp32c6_rev0_rom.elf": "0x40020878: systimer_hal_get_counter_value"
                " at ??:?\n",
            },
            "40020878",
            [
                (
                    "Decoded 0x40020878: systimer_hal_get_counter_value"
                    " at ROM (esp32c6_rev0_rom.elf)"
                )
            ],
            ["firmware.elf", "esp32c6_rev0_rom.elf"],
            id="rom-address",
        ),
        pytest.param(
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": ROM_ELF},
            {
                "firmware.elf": "0x40800334: esp_timer_impl_get_time at"
                " /IDF/components/esp_timer/src/esp_timer_impl_systimer.c:72\n"
            },
            "40800334",
            [
                (
                    "Decoded 0x40800334: esp_timer_impl_get_time at"
                    " /IDF/components/esp_timer/src/esp_timer_impl_systimer.c:72"
                )
            ],
            ["firmware.elf"],
            id="firmware-address",
        ),
        pytest.param(
            # A wild pointer into SRAM the app reuses (.bss_shared_bufs on the C6),
            # where addr2line would answer with ROM linker labels
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": ROM_ELF},
            {
                "firmware.elf": "0x4086b234: ?? ??:0\n",
                "esp32c6_rev0_rom.elf": "0x4086b234: _dram0_0_start at ??:?\n",
            },
            "4086B234",
            [],
            ["firmware.elf"],
            id="sram-address",
        ),
        pytest.param(
            "ESP32",
            {"esp32_rev0_rom.elf": ROM_ELF, "esp32_rev300_rom.elf": ROM_ELF},
            {
                "firmware.elf": "0x4000c2c8: ?? ??:0\n",
                "esp32_rev0_rom.elf": "0x4000c2c8: memcpy at ??:?\n",
                "esp32_rev300_rom.elf": "0x4000c2c8: memcpy at ??:?\n",
            },
            "4000C2C8",
            [
                (
                    "Decoded 0x4000c2c8: memcpy at ROM"
                    " (esp32_rev0_rom.elf, esp32_rev300_rom.elf)"
                )
            ],
            None,
            id="revisions-agree",
        ),
        pytest.param(
            # The chip revision isn't known here, so a disputed name is dropped
            "ESP32C3",
            {f"esp32c3_rev{rev}_rom.elf": ROM_ELF for rev in ("0", "3", "101")},
            {
                "firmware.elf": "0x40037e52: ?? ??:0\n",
                "esp32c3_rev0_rom.elf": "0x40037e52: memcpy at ??:?\n",
                "esp32c3_rev101_rom.elf": "0x40037e52: memset at ??:?\n",
                "esp32c3_rev3_rom.elf": "0x40037e52: strlen at ??:?\n",
            },
            "40037e52",
            [],
            [
                "firmware.elf",
                "esp32c3_rev0_rom.elf",
                "esp32c3_rev101_rom.elf",
                "esp32c3_rev3_rom.elf",
            ],
            id="revisions-disagree",
        ),
        pytest.param(
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": ROM_ELF},
            {"firmware.elf": NOT_FOUND, "esp32c6_rev0_rom.elf": NOT_FOUND},
            "40020878",
            [],
            None,
            id="unknown-to-rom",
        ),
        pytest.param(
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": ROM_ELF},
            {"firmware.elf": NOT_FOUND, "esp32c6_rev0_rom.elf": "0x40020878: ??\n"},
            "40020878",
            [],
            None,
            id="no-symbol-in-rom",
        ),
        pytest.param(
            # Without esp-rom-elfs installed, a ROM address is skipped as before
            "ESP32C6",
            {},
            {"firmware.elf": NOT_FOUND},
            "40020878",
            [],
            ["firmware.elf"],
            id="no-rom-elfs",
        ),
        pytest.param(
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": b""},
            {"firmware.elf": NOT_FOUND},
            "40020878",
            [],
            ["firmware.elf"],
            id="empty-rom-elf",
        ),
        pytest.param(
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": b"\x7fELF\x02\x01" + bytes(58)},
            {"firmware.elf": NOT_FOUND},
            "40020878",
            [],
            ["firmware.elf"],
            id="elf64-rom-elf",
        ),
        pytest.param(
            # An addr2line failure on a ROM ELF only skips the ROM name
            "ESP32C6",
            {"esp32c6_rev0_rom.elf": ROM_ELF},
            {"firmware.elf": NOT_FOUND, "esp32c6_rev0_rom.elf": None},
            "40020878",
            [],
            None,
            id="rom-addr2line-fails",
        ),
    ],
)
def test_decode_pc_with_rom_elfs(
    native_build: Path,
    caplog: pytest.LogCaptureFixture,
    variant: str,
    rom_elfs: dict[str, object],
    outputs: dict[str, str | None],
    addr: str,
    decoded: list[str],
    elfs_run: list[str] | None,
) -> None:
    CORE.data[KEY_ESP32] = {KEY_VARIANT: variant}
    for name, content in rom_elfs.items():
        if content is ROM_ELF:
            _write_elf(native_build / name, [ROM_CODE, ROM_SHARED_BUFS])
        else:
            (native_build / name).write_bytes(content)
    run: list[str] = []

    def check_output(command: list[str], close_fds: bool = False) -> bytes:  # noqa: ARG001
        run.append(name := _elf_name(command))
        if (output := outputs[name]) is None:
            raise OSError("addr2line failed")
        return output.encode()

    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=check_output),
    ):
        _decode_pc({}, addr)

    assert [r.getMessage() for r in caplog.records if "Decoded" in r.getMessage()] == (
        decoded
    )
    if elfs_run is not None:
        assert run == elfs_run


def test_platformio_toolchain_never_looks_up_rom_elfs(tmp_path: Path) -> None:
    """The ROM lookup resolves the ESP-IDF env, which PlatformIO builds must not."""
    CORE.toolchain = Toolchain.PLATFORMIO
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32C6"}
    idedata = MagicMock(
        addr2line_path=str(ADDR2LINE), firmware_elf_path=str(tmp_path / "fw.elf")
    )
    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=idedata),
        patch.object(idf_toolchain, "get_rom_elfs") as get_rom_elfs,
        patch("subprocess.check_output", return_value=NOT_FOUND.encode()),
    ):
        _decode_pc({}, "40020878")

    get_rom_elfs.assert_not_called()


def test_code_ranges_reads_executable_sections(tmp_path: Path) -> None:
    """Only allocated, executable sections count as code."""
    elf = tmp_path / "rom.elf"
    _write_elf(elf, [ROM_CODE, ROM_SHARED_BUFS])
    assert elf32.code_ranges(elf) == ((0x40000000, 0x40042196),)
    elf32.code_ranges.cache_clear()


@pytest.mark.parametrize(
    ("release", "found"),
    [
        pytest.param(str(idf_toolchain.MIN_ROM_ELFS_VERSION), True, id="supported"),
        pytest.param("20241011", False, id="missing-newer-revisions"),
        pytest.param("esp-rom-elfs", False, id="undated"),
    ],
)
def test_get_rom_elfs(tmp_path: Path, release: str, found: bool) -> None:
    """The variant's ROM ELFs from a recent esp-rom-elfs release, sorted."""
    rom_elf_dir = tmp_path / release
    rom_elf_dir.mkdir()
    for name in (
        "esp32c3_rev3_rom.elf",
        "esp32c3_rev0_rom.elf",
        "esp32c6_rev0_rom.elf",
    ):
        (rom_elf_dir / name).write_bytes(b"")
    with patch.object(
        idf_toolchain,
        "_get_idf_env",
        return_value={"ESP_ROM_ELF_DIR": f"{rom_elf_dir}/"},
    ):
        assert idf_toolchain.get_rom_elfs("ESP32C3") == (
            [rom_elf_dir / "esp32c3_rev0_rom.elf", rom_elf_dir / "esp32c3_rev3_rom.elf"]
            if found
            else []
        )


def test_get_rom_elfs_without_a_directory(tmp_path: Path) -> None:
    """No ESP_ROM_ELF_DIR, or one that does not exist, gives no ROM ELFs."""
    with patch.object(idf_toolchain, "_get_idf_env", return_value={}):
        assert idf_toolchain.get_rom_elfs("ESP32C3") == []
    missing = tmp_path / str(idf_toolchain.MIN_ROM_ELFS_VERSION)
    with patch.object(
        idf_toolchain, "_get_idf_env", return_value={"ESP_ROM_ELF_DIR": str(missing)}
    ):
        assert idf_toolchain.get_rom_elfs("ESP32C3") == []
