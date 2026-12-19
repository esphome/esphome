"""Tests for decoding crash addresses that point into the chip's mask ROM."""

from __future__ import annotations

from collections.abc import Generator
import logging
from pathlib import Path
import struct
from typing import Self
from unittest.mock import MagicMock, patch

import pytest

from esphome.components import esp32
from esphome.components.esp32 import _decode_pc
from esphome.const import KEY_ESP32, KEY_VARIANT, Toolchain
from esphome.core import CORE
from esphome.espidf import toolchain as idf_toolchain

ADDR2LINE = Path("/toolchain/riscv32-esp-elf-addr2line")

SHF_WRITE_ALLOC = 0x3
SHF_ALLOC_EXECINSTR = 0x6
# Section layout of esp32c6_rev0_rom.elf: ROM code, and SRAM the app reuses
ROM_CODE = (0x40000000, 0x42196, SHF_ALLOC_EXECINSTR)
ROM_SHARED_BUFS = (0x4086AD08, 0x13908, SHF_WRITE_ALLOC)


def _elf_header(e_shoff: int, e_shentsize: int, e_shnum: int) -> bytes:
    """An ELF32 LE header pointing at a section header table."""
    header = b"\x7fELF\x01\x01\x01" + bytes(9)
    # e_type .. e_shentsize, then e_shnum and e_shstrndx
    header += struct.pack(
        "<HHIIIIIHHHH", 2, 0xF3, 1, 0, 0, e_shoff, 0, 52, 0, 0, e_shentsize
    )
    return header + struct.pack("<HH", e_shnum, 0)


def _write_elf(path: Path, sections: list[tuple[int, int, int]]) -> None:
    """Write an ELF32 LE file with a section header table and no contents."""
    shdrs = bytes(40)  # SHN_UNDEF
    for addr, size, flags in sections:
        sh_type = 8 if flags & 0x1 else 1  # SHT_NOBITS data, SHT_PROGBITS code
        shdrs += struct.pack("<10I", 0, sh_type, flags, addr, 0, size, 0, 0, 4, 0)
    path.write_bytes(_elf_header(52, 40, len(sections) + 1) + shdrs)


class _ReadSpy:
    """A file stand-in recording the size of every read."""

    def __init__(self, f, reads: list[int]) -> None:
        self._f = f
        self._reads = reads

    def __enter__(self) -> Self:
        return self

    def __exit__(self, *exc_info) -> None:
        self._f.close()

    def read(self, size: int = -1) -> bytes:
        self._reads.append(size)
        return self._f.read(size)

    def seek(self, *args) -> int:
        return self._f.seek(*args)

    def fileno(self) -> int:
        return self._f.fileno()


def _rom_elf(rom_elf_dir: Path, name: str) -> None:
    _write_elf(rom_elf_dir / name, [ROM_CODE, ROM_SHARED_BUFS])


@pytest.fixture
def native_build(tmp_path: Path) -> Generator[Path]:
    """A native ESP-IDF build of an ESP32-C6 with a firmware ELF and ROM ELF dir."""
    firmware_elf = tmp_path / "firmware.elf"
    firmware_elf.write_bytes(b"")
    rom_elf_dir = tmp_path / "esp-rom-elfs"
    rom_elf_dir.mkdir()
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32C6"}
    with (
        patch.object(idf_toolchain, "get_addr2line_path", return_value=ADDR2LINE),
        patch.object(idf_toolchain, "get_elf_path", return_value=firmware_elf),
        patch.object(idf_toolchain, "get_rom_elf_dir", return_value=rom_elf_dir),
    ):
        yield rom_elf_dir


def _addr2line(outputs: dict[str, str]):
    """A check_output stand-in answering per ELF file name."""

    def check_output(command, close_fds=False):  # noqa: ARG001
        return outputs[Path(command[command.index("-e") + 1]).name].encode()

    return check_output


def _elfs_run(run: MagicMock) -> list[str]:
    return [Path(c.args[0][c.args[0].index("-e") + 1]).name for c in run.call_args_list]


def _decoded(caplog: pytest.LogCaptureFixture) -> list[str]:
    return [r.getMessage() for r in caplog.records if "Decoded" in r.getMessage()]


def test_rom_address_is_named_from_rom_elf(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A PC that the firmware ELF can't name is decoded with the ROM ELF."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    # Another chip's ROM, which must not be consulted
    _rom_elf(native_build, "esp32c61_rev100_rom.elf")
    outputs = {
        "firmware.elf": "0x40020878: ?? ??:0\n",
        "esp32c6_rev0_rom.elf": "0x40020878: systimer_hal_get_counter_value at ??:?\n",
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)) as run,
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == [
        (
            "Decoded 0x40020878: systimer_hal_get_counter_value"
            " at ROM (esp32c6_rev0_rom.elf)"
        )
    ]
    assert _elfs_run(run) == ["firmware.elf", "esp32c6_rev0_rom.elf"]


def test_firmware_address_does_not_consult_rom(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """An address the firmware ELF names is reported as before."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    outputs = {
        "firmware.elf": "0x40800334: esp_timer_impl_get_time at"
        " /IDF/components/esp_timer/src/esp_timer_impl_systimer.c:72\n",
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)) as run,
    ):
        _decode_pc({}, "40800334")

    assert _decoded(caplog) == [
        (
            "Decoded 0x40800334: esp_timer_impl_get_time at"
            " /IDF/components/esp_timer/src/esp_timer_impl_systimer.c:72"
        )
    ]
    assert _elfs_run(run) == ["firmware.elf"]


def test_sram_address_is_not_named_from_rom_elf(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A wild pointer into heap/stack SRAM is not named after a ROM data symbol.

    The RISC-V ROM ELFs describe SRAM the application reuses (on the C6,
    .bss_shared_bufs at 0x4086ad08), where addr2line returns linker labels
    such as _dram0_0_start.
    """
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    outputs = {
        "firmware.elf": "0x4086b234: ?? ??:0\n",
        "esp32c6_rev0_rom.elf": "0x4086b234: _dram0_0_start at ??:?\n",
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)) as run,
    ):
        _decode_pc({}, "4086B234")

    assert _decoded(caplog) == []
    assert _elfs_run(run) == ["firmware.elf"]


def test_rom_revisions_that_agree_are_named(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """With several ROM revisions, a name every revision agrees on is used."""
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32"}
    _rom_elf(native_build, "esp32_rev0_rom.elf")
    _rom_elf(native_build, "esp32_rev300_rom.elf")
    outputs = {
        "firmware.elf": "0x4000c2c8: ?? ??:0\n",
        "esp32_rev0_rom.elf": "0x4000c2c8: memcpy at ??:?\n",
        "esp32_rev300_rom.elf": "0x4000c2c8: memcpy at ??:?\n",
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)),
    ):
        _decode_pc({}, "4000C2C8")

    assert _decoded(caplog) == [
        "Decoded 0x4000c2c8: memcpy at ROM (esp32_rev0_rom.elf, esp32_rev300_rom.elf)"
    ]


def test_rom_revisions_that_disagree_are_not_named(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """The chip revision isn't known here, so a disputed name is dropped."""
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32C3"}
    for revision in ("0", "3", "101"):
        _rom_elf(native_build, f"esp32c3_rev{revision}_rom.elf")
    outputs = {
        "firmware.elf": "0x40057e52: ?? ??:0\n",
        "esp32c3_rev0_rom.elf": "0x40057e52: memcpy at ??:?\n",
        "esp32c3_rev101_rom.elf": "0x40057e52: memset at ??:?\n",
        "esp32c3_rev3_rom.elf": "0x40057e52: strlen at ??:?\n",
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)),
    ):
        _decode_pc({}, "40057e52")

    assert _decoded(caplog) == []


@pytest.mark.parametrize(
    "rom_output",
    ["0x40020878: ?? ??:0\n", "0x40020878: ??\n"],
    ids=["unknown", "no-symbol"],
)
def test_rom_address_unknown_to_rom_is_dropped(
    native_build: Path, caplog: pytest.LogCaptureFixture, rom_output: str
) -> None:
    """An address no ELF can name stays silent, as before."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    outputs = {
        "firmware.elf": "0x40020878: ?? ??:0\n",
        "esp32c6_rev0_rom.elf": rom_output,
    }
    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=_addr2line(outputs)),
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []


def test_missing_rom_elf_dir_keeps_old_behaviour(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """Without esp-rom-elfs installed, a ROM address is silently skipped."""
    with (
        caplog.at_level(logging.WARNING),
        patch.object(idf_toolchain, "get_rom_elf_dir", return_value=None),
        patch(
            "subprocess.check_output",
            side_effect=_addr2line({"firmware.elf": "0x40020878: ?? ??:0\n"}),
        ) as run,
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []
    assert _elfs_run(run) == ["firmware.elf"]


@pytest.mark.parametrize(
    "rom_elf_bytes",
    [b"", b"\x7fELF\x02\x01" + bytes(58)],
    ids=["empty", "elf64"],
)
def test_malformed_rom_elf_is_skipped(
    native_build: Path, caplog: pytest.LogCaptureFixture, rom_elf_bytes: bytes
) -> None:
    """A ROM ELF that can't be parsed only skips the ROM name."""
    (native_build / "esp32c6_rev0_rom.elf").write_bytes(rom_elf_bytes)
    with (
        caplog.at_level(logging.WARNING),
        patch(
            "subprocess.check_output",
            side_effect=_addr2line({"firmware.elf": "0x40020878: ?? ??:0\n"}),
        ) as run,
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []
    assert _elfs_run(run) == ["firmware.elf"]


def test_unreadable_rom_elf_is_not_fatal(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """An OSError reading a ROM ELF must not stop the log decoder."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    with (
        caplog.at_level(logging.WARNING),
        patch.object(esp32, "_elf_code_ranges", side_effect=PermissionError("denied")),
        patch(
            "subprocess.check_output",
            side_effect=_addr2line({"firmware.elf": "0x40020878: ?? ??:0\n"}),
        ),
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []


def test_rom_addr2line_failure_is_not_fatal(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """An addr2line failure on a ROM ELF only skips the ROM name."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")

    def check_output(command, close_fds=False):  # noqa: ARG001
        if Path(command[command.index("-e") + 1]).name == "firmware.elf":
            return b"0x40020878: ?? ??:0\n"
        raise OSError("addr2line failed")

    with (
        caplog.at_level(logging.WARNING),
        patch("subprocess.check_output", side_effect=check_output),
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []


def test_unknown_variant_is_not_fatal(
    native_build: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """Without a resolved variant there is no ROM ELF to pick."""
    _rom_elf(native_build, "esp32c6_rev0_rom.elf")
    CORE.data.pop(KEY_ESP32)
    with (
        caplog.at_level(logging.WARNING),
        patch(
            "subprocess.check_output",
            side_effect=_addr2line({"firmware.elf": "0x40020878: ?? ??:0\n"}),
        ),
    ):
        _decode_pc({}, "40020878")

    assert _decoded(caplog) == []


def test_platformio_toolchain_never_looks_up_rom_elfs(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """The ROM lookup resolves the ESP-IDF env, which PlatformIO builds must not."""
    CORE.toolchain = Toolchain.PLATFORMIO
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32C6"}
    idedata = MagicMock(
        addr2line_path=str(ADDR2LINE), firmware_elf_path=str(tmp_path / "fw.elf")
    )
    with (
        caplog.at_level(logging.WARNING),
        patch("esphome.platformio.toolchain.get_idedata", return_value=idedata),
        patch.object(idf_toolchain, "get_rom_elf_dir") as get_rom_elf_dir,
        patch("subprocess.check_output", return_value=b"0x40020878: ?? ??:0\n"),
    ):
        _decode_pc({}, "40020878")

    get_rom_elf_dir.assert_not_called()
    assert _decoded(caplog) == []


def test_elf_code_ranges_reads_executable_sections(tmp_path: Path) -> None:
    """Only allocated, executable sections count as code."""
    elf = tmp_path / "rom.elf"
    _write_elf(elf, [ROM_CODE, ROM_SHARED_BUFS, (0x40050000, 0, SHF_ALLOC_EXECINSTR)])
    assert esp32._elf_code_ranges(elf) == ((0x40000000, 0x40042196),)


@pytest.mark.parametrize(
    ("e_shoff", "e_shentsize", "e_shnum"),
    [(52, 0xFFFF, 0xFFFF), (0xFFFFFFF0, 40, 2), (52, 40, 2), (52, 39, 1)],
    ids=["4gib-table", "offset-past-end", "truncated-table", "short-entries"],
)
def test_elf_code_ranges_rejects_bad_section_table(
    tmp_path: Path, e_shoff: int, e_shentsize: int, e_shnum: int
) -> None:
    """A corrupt header is rejected before any read larger than the file."""
    elf = tmp_path / "rom.elf"
    elf.write_bytes(_elf_header(e_shoff, e_shentsize, e_shnum) + bytes(40))
    reads: list[int] = []
    real_open = Path.open
    with (
        patch.object(
            Path,
            "open",
            lambda self, *args, **kwargs: _ReadSpy(
                real_open(self, *args, **kwargs), reads
            ),
        ),
        pytest.raises(ValueError),
    ):
        esp32._elf_code_ranges(elf)

    assert reads
    assert max(reads) <= elf.stat().st_size


def test_get_rom_elf_dir(tmp_path: Path) -> None:
    """ESP_ROM_ELF_DIR from the IDF env is used only when it is a directory."""
    with patch.object(idf_toolchain, "_get_idf_env", return_value={}):
        assert idf_toolchain.get_rom_elf_dir() is None
    with patch.object(
        idf_toolchain,
        "_get_idf_env",
        return_value={"ESP_ROM_ELF_DIR": str(tmp_path / "missing")},
    ):
        assert idf_toolchain.get_rom_elf_dir() is None
    with patch.object(
        idf_toolchain, "_get_idf_env", return_value={"ESP_ROM_ELF_DIR": f"{tmp_path}/"}
    ):
        assert idf_toolchain.get_rom_elf_dir() == tmp_path


def test_get_rom_elf_dir_inaccessible(tmp_path: Path) -> None:
    """A directory that can't be checked reads as missing, not an error.

    Path.is_dir() raises PermissionError for an inaccessible parent directory
    on some Python versions, so this simulates it rather than relying on
    filesystem permissions.
    """
    with (
        patch.object(
            idf_toolchain,
            "_get_idf_env",
            return_value={"ESP_ROM_ELF_DIR": str(tmp_path / "locked" / "roms")},
        ),
        patch.object(Path, "is_dir", side_effect=PermissionError("denied")),
    ):
        assert idf_toolchain.get_rom_elf_dir() is None
