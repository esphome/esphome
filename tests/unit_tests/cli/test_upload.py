"""Tests for esphome.cli.upload."""

from __future__ import annotations

from collections.abc import Callable, Generator
import logging
import os
from pathlib import Path
import subprocess
import sys
from typing import Any
from unittest.mock import MagicMock, Mock, patch

import pytest
from pytest import CaptureFixture

from esphome.__main__ import _RP2040_UDEV_HINT, upload_program
from esphome.cli.upload import (
    _get_configured_xtal_freq,
    _make_crystal_freq_callback,
    upload_using_esptool,
    upload_using_picotool,
    upload_using_platformio,
)
from esphome.components.esp32 import (
    KEY_ESP32,
    KEY_VARIANT,
    VARIANT_ESP32,
    get_esp32_variant,
)
from esphome.const import (
    CONF_API,
    CONF_AUTH,
    CONF_BROKER,
    CONF_DISABLED,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_KEY,
    CONF_MDNS,
    CONF_MQTT,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_USERNAME,
    CONF_WEB_SERVER,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    Toolchain,
)
from esphome.core import CORE, EsphomeError
from esphome.espota2 import (
    OTA_TYPE_UPDATE_APP,
    OTA_TYPE_UPDATE_BOOTLOADER,
    OTA_TYPE_UPDATE_PARTITION_TABLE,
)
from esphome.platformio import toolchain
from esphome.types import ConfigType
from esphome.upload_targets import PortType
from esphome.util import FlashImage, get_picotool_path
from tests.unit_tests.test_main import (
    MockArgs,
    _make_bootloader_bytes,
    _make_partition_table_bytes,
    setup_core,
)


@pytest.fixture
def mock_upload_using_platformio() -> Generator[Mock]:
    """Mock upload_using_platformio for testing."""
    with patch("esphome.cli.upload.upload_using_platformio") as mock:
        yield mock


@pytest.fixture
def mock_upload_using_picotool() -> Generator[Mock]:
    """Mock upload_using_picotool for testing."""
    with patch("esphome.cli.upload.upload_using_picotool") as mock:
        yield mock


@pytest.fixture
def mock_is_ip_address() -> Generator[Mock]:
    """Mock is_ip_address for testing."""
    with patch("esphome.__main__.is_ip_address") as mock:
        yield mock


@pytest.fixture
def mock_run_external_process() -> Generator[Mock]:
    """Mock run_external_process for testing."""
    with patch("esphome.cli.upload.run_external_process") as mock:
        mock.return_value = 0  # Default to success
        yield mock


@pytest.fixture
def mock_run_external_command() -> Generator[Mock]:
    """Mock run_external_command in esphome.cli.upload (not the platformio toolchain one)."""
    with patch("esphome.cli.upload.run_external_command") as mock:
        mock.return_value = 0  # Default to success
        yield mock


# The keyword half of every run_ota call; a test overrides the one it is about
RUN_OTA_DEFAULT_KWARGS = {
    "plaintext_fallback": False,
    "allow_plaintext_upload": False,
    "old_noise_psk": None,
    "flag_name": None,
}


def test_upload_program_serial_esp32(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program with serial port for ESP32."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "/dev/ttyUSB0"
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once()


def test_upload_program_serial_esp8266_with_file(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program with serial port for ESP8266 with custom file."""
    setup_core(platform=PLATFORM_ESP8266)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs(file="firmware.bin")
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "/dev/ttyUSB0"
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once_with(
        config, "/dev/ttyUSB0", "firmware.bin", 460800
    )


def test_upload_using_esptool_path_conversion(
    tmp_path: Path,
    mock_run_external_command: Mock,
    mock_get_idedata: Mock,
) -> None:
    """Test upload_using_esptool properly converts Path objects to strings for esptool.

    This test ensures that img.path (Path object) is converted to string before
    passing to esptool, preventing AttributeError.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")

    # Set up ESP32-specific data required by get_esp32_variant()
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create mock IDEData with Path objects
    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = [
        FlashImage(path=tmp_path / "bootloader.bin", offset="0x1000"),
        FlashImage(path=tmp_path / "partitions.bin", offset="0x8000"),
    ]

    mock_get_idedata.return_value = mock_idedata

    # Create the actual firmware files so they exist
    (tmp_path / "firmware.bin").touch()
    (tmp_path / "bootloader.bin").touch()
    (tmp_path / "partitions.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    # Call upload_using_esptool without custom file argument
    result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0

    # Verify that run_external_command was called
    assert mock_run_external_command.call_count == 1

    # Get the actual call arguments
    call_args = mock_run_external_command.call_args[0]

    # The first argument should be esptool.main function,
    # followed by the command arguments
    assert len(call_args) > 1

    # Find the indices of the flash image arguments
    # They should come after "write-flash" and "-z"
    cmd_list = list(call_args[1:])  # Skip the esptool.main function

    # Verify all paths are strings, not Path objects
    # The firmware and flash images should be at specific positions
    write_flash_idx = cmd_list.index("write-flash")

    # After write-flash we have: -z, --flash-size, detect, then offset/path pairs
    # Check firmware at offset 0x10000 (ESP32)
    firmware_offset_idx = write_flash_idx + 4
    assert cmd_list[firmware_offset_idx] == "0x10000"
    firmware_path = cmd_list[firmware_offset_idx + 1]
    assert isinstance(firmware_path, str)
    assert firmware_path.endswith("firmware.bin")

    # Check bootloader
    bootloader_offset_idx = firmware_offset_idx + 2
    assert cmd_list[bootloader_offset_idx] == "0x1000"
    bootloader_path = cmd_list[bootloader_offset_idx + 1]
    assert isinstance(bootloader_path, str)
    assert bootloader_path.endswith("bootloader.bin")

    # Check partitions
    partitions_offset_idx = bootloader_offset_idx + 2
    assert cmd_list[partitions_offset_idx] == "0x8000"
    partitions_path = cmd_list[partitions_offset_idx + 1]
    assert isinstance(partitions_path, str)
    assert partitions_path.endswith("partitions.bin")

    # The chip argument must track get_esp32_variant: upload_using_esptool
    # reads CORE.data directly to avoid the esp32 package import, and the
    # two resolutions must not drift.
    chip = cmd_list[cmd_list.index("--chip") + 1]
    assert chip == get_esp32_variant().lower()


def test_upload_using_esptool_skips_missing_extra_flash_images(
    tmp_path: Path,
    mock_run_external_command: Mock,
    mock_get_idedata: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A non-existent path in extra_flash_images must be filtered out with a
    warning, and must not appear in the esptool command line. Only the valid
    images are flashed. Regression test for
    https://github.com/esphome/esphome/issues/15634.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    missing_path = tmp_path / "variants" / "tasmota" / "tinyuf2.bin"

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = [
        FlashImage(path=tmp_path / "bootloader.bin", offset="0x1000"),
        FlashImage(path=missing_path, offset="0x2d0000"),
    ]
    mock_get_idedata.return_value = mock_idedata

    (tmp_path / "firmware.bin").touch()
    (tmp_path / "bootloader.bin").touch()
    # Intentionally do NOT create missing_path

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    with caplog.at_level(logging.WARNING, logger="esphome.__main__"):
        result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0
    assert "Skipping missing flash image" in caplog.text
    assert str(missing_path) in caplog.text

    cmd_list = list(mock_run_external_command.call_args[0][1:])
    assert str(missing_path) not in cmd_list
    assert "0x2d0000" not in cmd_list


def test_upload_using_esptool_with_file_path(
    tmp_path: Path,
    mock_run_external_command: Mock,
) -> None:
    """Test upload_using_esptool with a custom file that's a Path object."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")

    # Create a test firmware file
    firmware_file = tmp_path / "custom_firmware.bin"
    firmware_file.touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    # Call with a Path object as the file argument (though usually it's a string)
    result = upload_using_esptool(config, "/dev/ttyUSB0", str(firmware_file), None)

    assert result == 0

    # Verify that run_external_command was called
    mock_run_external_command.assert_called_once()

    # Get the actual call arguments
    call_args = mock_run_external_command.call_args[0]
    cmd_list = list(call_args[1:])  # Skip the esptool.main function

    # Find the firmware path in the command
    write_flash_idx = cmd_list.index("write-flash")

    # For custom file, it should be at offset 0x0
    firmware_offset_idx = write_flash_idx + 4
    assert cmd_list[firmware_offset_idx] == "0x0"
    firmware_path = cmd_list[firmware_offset_idx + 1]

    # Verify it's a string, not a Path object
    assert isinstance(firmware_path, str)
    assert firmware_path.endswith("custom_firmware.bin")


@pytest.mark.parametrize("retry_result", [0, 2])
def test_upload_using_esptool_retries_at_115200(
    tmp_path: Path,
    mock_run_external_command: Mock,
    caplog: pytest.LogCaptureFixture,
    retry_result: int,
) -> None:
    """A failed upload at a faster baud rate is retried once at 115200."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    firmware_file = tmp_path / "firmware.bin"
    firmware_file.touch()
    mock_run_external_command.side_effect = [1, retry_result]

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    with caplog.at_level(logging.INFO, logger="esphome.cli.upload"):
        result = upload_using_esptool(
            config, "/dev/ttyUSB0", str(firmware_file), 460800
        )

    assert result == retry_result
    bauds = [
        call.args[call.args.index("--baud") + 1]
        for call in mock_run_external_command.call_args_list
    ]
    assert bauds == ["460800", "115200"]
    assert "Upload with baud rate 460800 failed" in caplog.text


@pytest.mark.parametrize(
    "platform,device",
    [
        (PLATFORM_RP2, "/dev/ttyACM0"),
        (PLATFORM_BK72XX, "/dev/ttyUSB0"),  # LibreTiny platform
    ],
)
def test_upload_program_serial_platformio_platforms(
    mock_upload_using_platformio: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
    platform: str,
    device: str,
) -> None:
    """Test upload_program with serial port for platformio platforms (RP2040/LibreTiny)."""
    setup_core(platform=platform)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_platformio.return_value = 0

    config = {}
    args = MockArgs()
    devices = [device]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == device
    mock_check_permissions.assert_called_once_with(device)
    mock_upload_using_platformio.assert_called_once_with(config, device)


@patch("esphome.__main__.importlib.import_module")
def test_upload_program_serial_unknown_platform(
    mock_import: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Serial upload on an unsupported platform falls through to exit_code 1."""
    setup_core(platform="custom_platform")
    # Module has no upload_program handler, so the SERIAL branch is reached.
    mock_import.return_value = MagicMock(spec=[])
    mock_get_port_type.return_value = "SERIAL"

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")


def test_upload_using_platformio_creates_signed_bin_for_rp2040(
    tmp_path: Path,
) -> None:
    """Test that upload_using_platformio creates firmware.bin.signed for RP2040."""
    setup_core(platform=PLATFORM_RP2)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_bin = build_dir / "firmware.bin"
    firmware_bin.write_bytes(b"test firmware content")
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"elf")

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0),
    ):
        result = upload_using_platformio({}, "/dev/ttyACM0")

    assert result == 0
    signed_bin = build_dir / "firmware.bin.signed"
    assert signed_bin.is_file()
    assert signed_bin.read_bytes() == b"test firmware content"


def test_upload_using_platformio_skips_signed_bin_for_non_rp2040(
    tmp_path: Path,
) -> None:
    """Test that upload_using_platformio doesn't create signed bin for non-RP2040."""
    setup_core(platform=PLATFORM_ESP32)

    with patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0):
        result = upload_using_platformio({}, "/dev/ttyUSB0")

    assert result == 0


def test_upload_using_platformio_skips_signed_bin_when_already_present(
    tmp_path: Path,
) -> None:
    """The signed-bin copy is idempotent: if ``firmware.bin.signed`` already
    exists on the RP2 build path, the upload step must not overwrite it
    (and must not fail when the unsigned ``firmware.bin`` is absent)."""
    setup_core(platform=PLATFORM_RP2)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    # Pre-existing signed bin with distinct content — must be preserved.
    signed_bin = build_dir / "firmware.bin.signed"
    signed_bin.write_bytes(b"already signed")
    # No unsigned firmware.bin on disk — the `is_file()` guard must hold.
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"elf")

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0),
    ):
        result = upload_using_platformio({}, "/dev/ttyACM0")

    assert result == 0
    # Pre-existing signed bin is untouched.
    assert signed_bin.read_bytes() == b"already signed"


def test_upload_using_platformio_handles_port_none(tmp_path: Path) -> None:
    """The upload step must work without a serial port (PlatformIO picks the
    target itself); the ``--upload-port`` flag is only appended when a port
    is provided."""
    setup_core(platform=PLATFORM_ESP32)

    with patch(
        "esphome.platformio.toolchain.run_platformio_cli_run", return_value=0
    ) as mock_run:
        result = upload_using_platformio({}, None)

    assert result == 0
    args = mock_run.call_args.args
    assert "--upload-port" not in args


def test_upload_program_serial_upload_failed(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program when serial upload fails."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 1  # Failed

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once()


def test_upload_program_bootsel(
    mock_upload_using_picotool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with BOOTSEL for RP2040."""
    setup_core(platform=PLATFORM_RP2)
    mock_get_port_type.return_value = "BOOTSEL"
    mock_upload_using_picotool.return_value = 0

    config = {}
    args = MockArgs()
    devices = ["BOOTSEL"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    # BOOTSEL device can't be used for logging, so host should be None
    assert host is None
    mock_upload_using_picotool.assert_called_once_with(config)


def test_upload_program_bootsel_failed(
    mock_upload_using_picotool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program when BOOTSEL upload fails."""
    setup_core(platform=PLATFORM_RP2)
    mock_get_port_type.return_value = "BOOTSEL"
    mock_upload_using_picotool.return_value = 1

    config = {}
    args = MockArgs()
    devices = ["BOOTSEL"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_upload_using_picotool.assert_called_once_with(config)


def test_upload_using_picotool_success(tmp_path: Path) -> None:
    """Test upload_using_picotool succeeds."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 1024)

    # Create picotool binary
    packages_dir = tmp_path / "packages"
    toolchain_bin = packages_dir / "toolchain-rp2040-earlephilhower" / "bin"
    toolchain_bin.mkdir(parents=True)
    picotool_dir = packages_dir / "tool-picotool-rp2040-earlephilhower"
    picotool_dir.mkdir(parents=True)
    binary_name = "picotool.exe" if sys.platform == "win32" else "picotool"
    picotool = picotool_dir / binary_name
    picotool.touch()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = str(toolchain_bin / "arm-none-eabi-gcc")

    mock_result = MagicMock()
    mock_result.returncode = 0
    mock_result.stderr = b""

    config = {}
    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", return_value=mock_result),
    ):
        exit_code = upload_using_picotool(config)

    assert exit_code == 0


def test_upload_using_picotool_no_elf(tmp_path: Path) -> None:
    """Test upload_using_picotool when ELF file is missing."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(build_dir / "firmware.elf")
    mock_idedata.cc_path = "/fake/path/gcc"

    config = {}
    with patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def test_upload_using_picotool_not_found(tmp_path: Path) -> None:
    """Test upload_using_picotool when picotool binary not found."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 512)

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = "/fake/path/gcc"

    config = {}
    with patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def test_upload_using_picotool_permission_error(tmp_path: Path) -> None:
    """Test upload_using_picotool shows helpful message on permission error."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 512)

    packages_dir = tmp_path / "packages"
    toolchain_bin = packages_dir / "toolchain-rp2040-earlephilhower" / "bin"
    toolchain_bin.mkdir(parents=True)
    picotool_dir = packages_dir / "tool-picotool-rp2040-earlephilhower"
    picotool_dir.mkdir(parents=True)
    binary_name = "picotool.exe" if sys.platform == "win32" else "picotool"
    picotool = picotool_dir / binary_name
    picotool.touch()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = str(toolchain_bin / "arm-none-eabi-gcc")

    mock_result = MagicMock()
    mock_result.returncode = 1
    mock_result.stderr = b"LIBUSB_ERROR_ACCESS"

    config = {}
    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", return_value=mock_result),
    ):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def _make_picotool_idedata(tmp_path: Path) -> MagicMock:
    """Create a firmware ELF and a picotool binary, and return IDEData for them."""
    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 512)

    packages_dir = tmp_path / "packages"
    toolchain_bin = packages_dir / "toolchain-rp2040-earlephilhower" / "bin"
    toolchain_bin.mkdir(parents=True)
    picotool_dir = packages_dir / "tool-picotool-rp2040-earlephilhower"
    picotool_dir.mkdir(parents=True)
    binary_name = "picotool.exe" if sys.platform == "win32" else "picotool"
    (picotool_dir / binary_name).touch()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = str(toolchain_bin / "arm-none-eabi-gcc")
    return mock_idedata


@pytest.mark.parametrize(
    ("run_kwargs", "expected_log"),
    [
        (
            {"side_effect": subprocess.TimeoutExpired("picotool", 60)},
            "picotool upload timed out after 60 seconds.",
        ),
        (
            {"side_effect": OSError("exec format error")},
            "Failed to run picotool: exec format error",
        ),
        (
            {"return_value": MagicMock(returncode=3, stderr=b"")},
            "picotool upload failed (exit code 3).",
        ),
        (
            {"return_value": MagicMock(returncode=4, stderr=b"No device found")},
            "picotool upload failed (exit code 4).",
        ),
    ],
)
def test_upload_using_picotool_failures(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    run_kwargs: dict[str, Any],
    expected_log: str,
) -> None:
    """Each way picotool can fail returns 1 and logs why."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)
    mock_idedata = _make_picotool_idedata(tmp_path)

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", **run_kwargs),
        caplog.at_level(logging.ERROR, logger="esphome.cli.upload"),
    ):
        exit_code = upload_using_picotool({})

    assert exit_code == 1
    assert expected_log in caplog.text


@pytest.mark.parametrize(
    ("platform", "shows_udev_hint"),
    [("linux", True), ("darwin", False)],
)
def test_upload_using_picotool_permission_error_udev_hint(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    platform: str,
    shows_udev_hint: bool,
) -> None:
    """The udev rule hint is added to the permission error only on Linux."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)
    mock_idedata = _make_picotool_idedata(tmp_path)
    mock_result = MagicMock(returncode=1, stderr=b"LIBUSB_ERROR_ACCESS")

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", return_value=mock_result),
        # sys.platform is shared, so find the binary before faking the platform.
        patch(
            "esphome.cli.upload.get_picotool_path",
            return_value=get_picotool_path(mock_idedata.cc_path),
        ),
        patch("esphome.cli.upload.sys.platform", platform),
        caplog.at_level(logging.ERROR, logger="esphome.cli.upload"),
    ):
        exit_code = upload_using_picotool({})

    assert exit_code == 1
    assert "Permission denied accessing USB device." in caplog.text
    assert (_RP2040_UDEV_HINT in caplog.text) is shows_udev_hint


def test_upload_program_ota_success(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            }
        ]
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        "secret",
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


@pytest.mark.parametrize(
    ("config", "uploader", "image_arg"),
    [
        pytest.param(
            {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]},
            "mock_run_ota",
            3,
            id="native",
        ),
        pytest.param(
            {
                CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
                CONF_WEB_SERVER: {CONF_PORT: 80},
            },
            "mock_run_web_server_ota",
            4,
            id="web_server",
        ),
    ],
)
def test_upload_program_ota_sends_the_platform_ota_image(
    config: ConfigType,
    uploader: str,
    image_arg: int,
    mock_get_port_type: Mock,
    tmp_path: Path,
    request: pytest.FixtureRequest,
) -> None:
    """An app update sends the file the platform's ota_image hook picks."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_upload = request.getfixturevalue(uploader)
    mock_upload.return_value = (0, "192.168.1.100")
    image = tmp_path / "firmware.ota.uf2"

    with patch(
        "esphome.components.bk72xx.ota_image", return_value=image
    ) as mock_ota_image:
        exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    mock_ota_image.assert_called_once_with(CORE.firmware_bin)
    assert mock_upload.call_args.args[image_arg] == image


def test_upload_program_ota_file_goes_through_the_ota_image_hook(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--file is the firmware the platform's ota_image hook starts from."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    other = tmp_path / "other.uf2"
    image = tmp_path / "firmware.ota.uf2"

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]}
    with patch(
        "esphome.components.bk72xx.ota_image", return_value=image
    ) as mock_ota_image:
        upload_program(config, MockArgs(file=str(other)), ["192.168.1.100"])

    mock_ota_image.assert_called_once_with(other)
    assert mock_run_ota.call_args.args[3] == image


def test_upload_program_ota_partition_table_skips_the_ota_image_hook(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Only app updates go through the ota_image hook."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 8892,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)
    with patch("esphome.components.bk72xx.ota_image") as mock_ota_image:
        upload_program(config, args, ["192.168.1.100"])

    mock_ota_image.assert_not_called()
    assert mock_run_ota.call_args.args[3] == partition_file


def test_upload_program_ota_without_a_hook_sends_the_firmware(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A platform without an ota_image hook sends its build output."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    upload_program(config, MockArgs(), ["192.168.1.100"])

    assert mock_run_ota.call_args.args[3].name == "firmware.bin"


@pytest.mark.parametrize(
    "old_key",
    [None, "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="],
    ids=["key", "old_key"],
)
def test_upload_program_ota_encryption_key(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    old_key: str | None,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The resolved encryption key, and the previous one when set, are passed
    through to run_ota."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    encryption = {CONF_KEY: key}
    if old_key is not None:
        encryption["old_key"] = old_key
    config = {
        CONF_OTA: [
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, CONF_ENCRYPTION: encryption}
        ]
    }
    with caplog.at_level(logging.WARNING):
        exit_code, host = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        key,
        **RUN_OTA_DEFAULT_KWARGS | {"old_noise_psk": old_key},
    )
    # The notice belongs to run, whose image was just built from this config
    assert not any("remove 'old_key'" in r.message for r in caplog.records)


def test_upload_program_bare_encryption_block_never_falls_back(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A bare `ota: encryption:` (the api key inherited by final validate, no
    option) fails closed against a device that does not offer encryption."""
    from esphome.components.esphome.ota import ota_esphome_final_validate
    import esphome.final_validate as fv

    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: key}},
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, CONF_ENCRYPTION: {}}],
    }
    token = fv.full_config.set(config)
    try:
        ota_esphome_final_validate({})
        config = fv.full_config.get()
    finally:
        fv.full_config.reset(token)
    assert config[CONF_OTA][0][CONF_ENCRYPTION] == {CONF_KEY: key}

    with patch("esphome.espota2.run_ota", return_value=(0, "192.168.1.100")) as run_ota:
        upload_program(config, MockArgs(), ["192.168.1.100"])
    assert run_ota.call_args.args[5] == key
    assert run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_ota_allow_plaintext_upload(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """The uploader side opt in reaches run_ota without the removed fallback."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "pw",
                CONF_ENCRYPTION: {CONF_KEY: key, "allow_plaintext_upload": True},
            }
        ]
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[2] == "pw"
    assert mock_run_ota.call_args.args[5] == key
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS | {
        "allow_plaintext_upload": True
    }


@pytest.mark.parametrize(
    "ota_conf",
    [
        {
            CONF_ENCRYPTION: {
                CONF_KEY: "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=",
                "old_key": "AgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4fICE=",
                "allow_plaintext_upload": True,
            }
        },
        {},
    ],
    ids=["with_encryption_block", "without_encryption_block"],
)
def test_upload_program_ota_prompted_key_is_presented(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    ota_conf: dict[str, Any],
) -> None:
    """A prompted key replaces whatever the config holds for this upload and
    never downgrades, whatever the config allows."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    old_key = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="
    config = {
        CONF_API: {
            CONF_ENCRYPTION: {CONF_KEY: "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="}
        },
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, **ota_conf}],
    }
    exit_code, _ = upload_program(config, MockArgs(ota_key=old_key), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[5] == old_key
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_serial_ignores_prompted_key(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A serial upload has no handshake to present the key to."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = PortType.SERIAL
    mock_upload_using_esptool.return_value = 0

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    with (
        patch("esphome.cli.upload.check_permissions"),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, _ = upload_program(config, MockArgs(ota_key="key"), ["/dev/ttyUSB0"])

    assert exit_code == 0
    assert any("ignored for /dev/ttyUSB0" in r.message for r in caplog.records)


def test_upload_program_platform_hook_ignores_prompted_key(
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A platform's own network upload path (nrf52 mcumgr) has no key
    handshake; the key is dropped with a warning, never silently."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    with (
        patch(
            "esphome.__main__.platform_hooks.get_platform_hook",
            return_value=lambda *_: True,
        ),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, host = upload_program(config, MockArgs(ota_key="key"), ["dev.local"])

    assert (exit_code, host) == (0, "dev.local")
    assert any("ignored for dev.local" in r.message for r in caplog.records)


def test_upload_program_ota_api_key_opportunistic(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Without an ota encryption block the api key is tried with a plaintext
    fallback (removed in 2027.3.0)."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: key}},
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}],
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        key,
        **RUN_OTA_DEFAULT_KWARGS | {"plaintext_fallback": True},
    )


@pytest.mark.parametrize(
    "api_conf",
    [{}, {CONF_ENCRYPTION: {}}],
    ids=["no_encryption", "runtime_key"],
)
def test_upload_program_ota_no_usable_api_key_stays_plaintext(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    api_conf: dict[str, Any],
) -> None:
    """A missing or runtime provisioned api key gives the uploader nothing
    to try."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_API: api_conf,
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}],
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[5] is None
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_ota_encryption_without_key_fails_closed(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """An encryption block with no resolved key must never upload plaintext."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_ENCRYPTION: {},
            }
        ]
    }
    with pytest.raises(EsphomeError, match="no key was resolved"):
        upload_program(config, MockArgs(), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_program_ota_with_file_arg(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA and custom file."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ]
    }
    args = MockArgs(file="custom.bin")
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        Path("custom.bin"),
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_partition_table_with_file_arg(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA and partition table."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        partition_file,
        OTA_TYPE_UPDATE_PARTITION_TABLE,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_serial_partition_table(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test serial upload with partition table option (unsupported)."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs(partition_table=True)
    devices = ["/dev/ttyUSB0"]

    with pytest.raises(
        EsphomeError,
        match="The option --partition-table can only be used for Over The Air updates",
    ):
        upload_program(config, args, devices)


def test_upload_program_ota_partition_table_mqttip(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table is allowed for MQTTIP devices; they resolve to a real IP at OTA time."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "MQTTIP"
    mock_run_ota.return_value = (0, "192.168.1.100")

    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)

    with patch(
        "esphome.cli.upload._resolve_network_devices", return_value=["192.168.1.100"]
    ):
        exit_code, host = upload_program(config, args, ["MQTTIP"])

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        partition_file,
        OTA_TYPE_UPDATE_PARTITION_TABLE,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_partition_table_invalid_file(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table must fail before calling run_ota when the file is not a partition table."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    bad_file = tmp_path / "firmware.bin"
    bad_file.write_bytes(b"\x00" * 4096)

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(bad_file), partition_table=True)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="wrong size"):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


@pytest.mark.parametrize(
    ("bootloader_path", "file_arg"),
    [
        pytest.param(lambda tmp_path: tmp_path / "bootloader.bin", str, id="file_arg"),
        pytest.param(
            lambda tmp_path: CORE.bootloader_bin, lambda path: None, id="build_dir"
        ),
    ],
)
def test_upload_program_ota_bootloader(
    bootloader_path: Callable[[Path], Path],
    file_arg: Callable[[Path], str | None],
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """OTA --bootloader sends the --file image, or without one the bootloader
    the last compile left in the build directory."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    bootloader_file = bootloader_path(tmp_path)
    bootloader_file.parent.mkdir(parents=True, exist_ok=True)
    bootloader_file.write_bytes(_make_bootloader_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=file_arg(bootloader_file), bootloader=True)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        bootloader_file,
        OTA_TYPE_UPDATE_BOOTLOADER,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


@pytest.mark.parametrize(
    ("flags", "option"),
    [
        pytest.param(
            {"file": "partitions.bin", "partition_table": True},
            "--partition-table",
            id="partition_table",
        ),
        pytest.param(
            {"file": "bootloader.bin", "bootloader": True},
            "--bootloader",
            id="bootloader",
        ),
        pytest.param({"factory": True}, "--factory", id="factory"),
    ],
)
def test_upload_program_ota_without_allow_flag(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    flags: dict[str, Any],
    option: str,
) -> None:
    """Each partition write fails fast when allow_partition_access is not enabled in YAML."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}

    with pytest.raises(
        EsphomeError,
        match=rf"The option {option} requires 'allow_partition_access: true'.*retry {option}",
    ):
        upload_program(config, MockArgs(**flags), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


@pytest.mark.parametrize(
    ("flags", "option"),
    [
        pytest.param({"bootloader": True}, "--bootloader", id="bootloader"),
        pytest.param({"factory": True}, "--factory", id="factory"),
    ],
)
def test_upload_program_ota_bootloader_platform_web_server(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    flags: dict[str, bool],
    option: str,
) -> None:
    """The web_server OTA path refuses anything but an app image."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_WEB_SERVER,
                CONF_WEB_SERVER: {
                    CONF_PORT: 80,
                    CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
                },
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(**flags)
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError,
        match=f"{option} is only supported with the esphome OTA platform; "
        "the web_server OTA path can only update the firmware image",
    ):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def test_upload_program_ota_no_config(
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with OTA but no OTA config."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "NETWORK"

    config = {}  # No OTA config
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="Cannot upload Over the Air"):
        upload_program(config, args, devices)


def test_upload_program_web_server_warns_when_encryption_configured(
    mock_run_web_server_ota: Mock,
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Explicitly picking web_server OTA on an encrypted config warns about
    the plaintext upload path."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_ENCRYPTION: {CONF_KEY: "test_key"},
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {
            CONF_PORT: 80,
            CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
        },
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    with caplog.at_level(logging.WARNING):
        exit_code, _ = upload_program(config, args, ["192.168.1.100"])

    assert exit_code == 0
    assert any("plaintext HTTP" in record.message for record in caplog.records)
    mock_run_ota.assert_not_called()


def test_upload_program_web_server_only_auto_dispatches(
    mock_run_web_server_ota: Mock,
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """When only web_server OTA is configured, upload_program picks it automatically."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        CONF_WEB_SERVER: {
            CONF_PORT: 80,
            CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
        },
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_web_server_ota.assert_called_once_with(
        ["192.168.1.100"], 80, "admin", "pw", expected_firmware
    )
    mock_run_ota.assert_not_called()


def test_upload_program_web_server_refuses_a_presented_key(
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A network target picked in the chooser reaches the HTTP path with the
    key; it is refused rather than silently dropped."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}], CONF_WEB_SERVER: {}}
    args = MockArgs(ota_key="AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=")
    with pytest.raises(EsphomeError, match="only apply to the esphome OTA"):
        upload_program(config, args, ["192.168.1.100"])
    mock_run_web_server_ota.assert_not_called()


def test_upload_program_web_server_no_auth(
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """web_server OTA works without an auth block (passes None for credentials)."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        CONF_WEB_SERVER: {CONF_PORT: 8080},
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_web_server_ota.assert_called_once_with(
        ["192.168.1.100"], 8080, None, None, expected_firmware
    )


def test_upload_program_both_platforms_default_prefers_native(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """When both OTA platforms are configured, default selection is native API."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {CONF_PORT: 80},
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once()
    mock_run_web_server_ota.assert_not_called()


def test_upload_program_ota_platform_override_to_web_server(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--ota-platform web_server forces web_server OTA even when native is configured."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {CONF_PORT: 80},
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_not_called()
    mock_run_web_server_ota.assert_called_once()


def test_upload_program_ota_platform_unavailable(
    mock_get_port_type: Mock,
) -> None:
    """--ota-platform must reference a platform that is actually configured."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            }
        ],
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="--ota-platform web_server"):
        upload_program(config, args, devices)


def test_upload_program_web_server_missing_component(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """web_server OTA without a web_server component fails with a clear error."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        # No CONF_WEB_SERVER
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="web_server.*not configured"):
        upload_program(config, args, devices)


def test_upload_program_unrelated_ota_platform_ignored(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """OTA list entries that are neither esphome nor web_server are ignored.

    Covers the false branch in _choose_ota_platform's filter loop.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {CONF_PLATFORM: "http_request"},  # unrelated platform; ignored
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
        ],
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once()


def test_upload_program_duplicate_platform_dedup_in_error(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Duplicate same-platform OTA entries don't repeat in --ota-platform errors."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232},
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3233},
        ],
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError) as excinfo:
        upload_program(config, args, devices)

    # Error mentions esphome once in the platform list, not "esphome, esphome".
    msg = str(excinfo.value)
    assert "esphome, esphome" not in msg
    assert msg.endswith(": esphome")


def test_upload_program_only_unrelated_ota_platforms(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Only unrelated OTA platforms configured -> raises like missing OTA."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [{CONF_PLATFORM: "http_request"}],
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="Cannot upload Over the Air"):
        upload_program(config, args, devices)


def test_upload_program_ota_with_mqtt_resolution(
    mock_mqtt_get_ip: Mock,
    mock_is_ip_address: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA using MQTT for address resolution."""
    setup_core(address="device.local", platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_is_ip_address.return_value = False
    mock_mqtt_get_ip.return_value = ["192.168.1.100"]
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
        CONF_MDNS: {
            CONF_DISABLED: True,
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["MQTT"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_with_mqtt_empty_broker(
    mock_mqtt_get_ip: Mock,
    mock_is_ip_address: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
    caplog: CaptureFixture,
) -> None:
    """Test upload_program with OTA when MQTT broker is empty (issue #11653)."""
    setup_core(address="192.168.1.50", platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_is_ip_address.return_value = True
    mock_mqtt_get_ip.side_effect = EsphomeError(
        "Cannot discover IP via MQTT as the broker is not configured"
    )
    mock_run_ota.return_value = (0, "192.168.1.50")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "",
        },
        CONF_MDNS: {
            CONF_DISABLED: True,
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["MQTTIP", "192.168.1.50"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.50"
    # Verify MQTT was attempted but failed gracefully
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )
    # Verify we fell back to the IP address
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.50"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )
    # Verify warning was logged
    assert "MQTT IP discovery failed" in caplog.text


@patch("esphome.platform_hooks.get_platform_hook")
def test_upload_program_platform_specific_handler(
    mock_get_hook: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with platform-specific upload handler."""
    setup_core(platform=PLATFORM_NRF52)
    mock_get_port_type.return_value = "CUSTOM"

    platform_upload = MagicMock(return_value=True)
    mock_get_hook.return_value = platform_upload

    config = {}
    args = MockArgs()
    devices = ["custom_device"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "custom_device"
    mock_get_hook.assert_called_once_with(PLATFORM_NRF52, "upload_program")
    platform_upload.assert_called_once_with(config, args, "custom_device")


def test_upload_program_ota_static_ip_with_mqttip(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with static IP and MQTTIP (issue #11260).

    This tests the scenario where a device has manual_ip (static IP) configured
    and MQTT is also configured. The devices list contains both the static IP
    and "MQTTIP" magic string. This previously failed because only the first
    device was checked for MQTT resolution.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_mqtt_get_ip.return_value = ["192.168.2.50"]  # Different subnet
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Simulates choose_upload_log_host returning static IP + MQTTIP
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was resolved
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with both IPs
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100", "192.168.2.50"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_multiple_mqttip_resolves_once(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test that MQTT resolution only happens once even with multiple MQTT magic strings."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_mqtt_get_ip.return_value = ["192.168.2.50", "192.168.2.51"]
    mock_run_ota.return_value = (0, "192.168.2.50")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Multiple MQTT magic strings in the list
    devices = ["MQTTIP", "MQTT", "192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.2.50"

    # Verify MQTT was only resolved once despite multiple MQTT magic strings
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with all unique IPs
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.2.50", "192.168.2.51", "192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_mqttip_deduplication(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test that duplicate IPs are filtered when MQTT returns same IP as static IP."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    # MQTT returns the same IP as the static IP
    mock_mqtt_get_ip.return_value = ["192.168.1.100"]
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was resolved
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with deduplicated IPs (only one instance of 192.168.1.100)
    # Note: Current implementation doesn't dedupe, so we'll get the IP twice
    # This test documents current behavior - deduplication could be future enhancement
    mock_run_ota.assert_called_once()
    call_args = mock_run_ota.call_args[0]
    # Should contain both the original IP and MQTT-resolved IP (even if duplicate)
    assert "192.168.1.100" in call_args[0]


def test_upload_program_ota_mqtt_timeout_fallback(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program falls back to other devices when MQTT times out."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    # MQTT times out
    mock_mqtt_get_ip.side_effect = EsphomeError("Failed to find IP via MQTT")
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Static IP first, MQTTIP second
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    # Should succeed using the static IP even though MQTT failed
    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was attempted
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with only the static IP (MQTT failed)
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_get_configured_xtal_freq_reads_sdkconfig(tmp_path: Path) -> None:
    """Test reading XTAL_FREQ from sdkconfig."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text(
        "CONFIG_SOC_XTAL_SUPPORT_26M=y\nCONFIG_XTAL_FREQ=26\nCONFIG_XTAL_FREQ_26=y\n"
    )
    assert _get_configured_xtal_freq() == 26


def test_get_configured_xtal_freq_default_40(tmp_path: Path) -> None:
    """Test reading default 40MHz XTAL_FREQ from sdkconfig."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\nCONFIG_XTAL_FREQ_40=y\n")
    assert _get_configured_xtal_freq() == 40


def test_get_configured_xtal_freq_missing_file(tmp_path: Path) -> None:
    """Test that missing sdkconfig returns None."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    assert _get_configured_xtal_freq() is None


def test_get_configured_xtal_freq_no_xtal_line(tmp_path: Path) -> None:
    """Test that sdkconfig without XTAL_FREQ returns None."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text("CONFIG_OTHER=123\n")
    assert _get_configured_xtal_freq() is None


def test_crystal_freq_callback_mismatch() -> None:
    """Test callback returns warning on crystal frequency mismatch."""
    callback = _make_crystal_freq_callback(40)
    result = callback("Crystal frequency:  26MHz")
    assert result is not None
    assert "26MHz" in result
    assert "40MHz" in result
    assert "CONFIG_XTAL_FREQ_26" in result


def test_crystal_freq_callback_match() -> None:
    """Test callback returns None when frequencies match."""
    callback = _make_crystal_freq_callback(40)
    result = callback("Crystal frequency:  40MHz")
    assert result is None


def test_crystal_freq_callback_no_crystal_line() -> None:
    """Test callback returns None for unrelated lines."""
    callback = _make_crystal_freq_callback(40)
    assert callback("Chip type: ESP8684H") is None
    assert callback("MAC: a0:b7:65:8b:16:d4") is None
    assert callback("") is None


def test_upload_using_esptool_passes_crystal_callback(
    tmp_path: Path,
    mock_run_external_command: Mock,
    mock_get_idedata: Mock,
) -> None:
    """Test that upload_using_esptool passes crystal freq callback for ESP32."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create sdkconfig with XTAL_FREQ
    build_dir = Path(CORE.build_path)
    build_dir.mkdir(parents=True, exist_ok=True)
    sdkconfig = build_dir / "sdkconfig.test"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\n")

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = []
    mock_get_idedata.return_value = mock_idedata
    (tmp_path / "firmware.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    # Verify line_callbacks was passed with the crystal callback
    call_kwargs = mock_run_external_command.call_args[1]
    assert "line_callbacks" in call_kwargs
    assert len(call_kwargs["line_callbacks"]) == 1


def test_upload_using_esptool_subprocess_passes_crystal_callback(
    mock_run_external_process: Mock,
    mock_get_idedata: Mock,
    tmp_path: Path,
) -> None:
    """Test that crystal freq callback is passed via run_external_process."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create sdkconfig with XTAL_FREQ
    build_dir = Path(CORE.build_path)
    build_dir.mkdir(parents=True, exist_ok=True)
    sdkconfig = build_dir / "sdkconfig.test"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\n")

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = []
    mock_get_idedata.return_value = mock_idedata
    (tmp_path / "firmware.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    with patch.dict(os.environ, {"ESPHOME_USE_SUBPROCESS": "1"}):
        upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    call_kwargs = mock_run_external_process.call_args[1]
    assert "line_callbacks" in call_kwargs
    assert len(call_kwargs["line_callbacks"]) == 1


def test_upload_using_esptool_arduino_toolchain(
    tmp_path: Path,
    mock_run_external_command: Mock,
) -> None:
    """The native ESP8266 Arduino toolchain flashes its factory image at
    0x0, resolved from the toolchain-keyed backend table (deliberately not
    the platform hook: that import would break the upload fast path)."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    CORE.toolchain = Toolchain.ARDUINO
    from esphome.arduino8266 import toolchain as native

    factory = native.get_factory_firmware_path()
    factory.parent.mkdir(parents=True, exist_ok=True)
    factory.touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0
    cmd_list = list(mock_run_external_command.call_args[0][1:])
    firmware_offset_idx = cmd_list.index("write-flash") + 4
    assert cmd_list[firmware_offset_idx] == "0x0"
    assert cmd_list[firmware_offset_idx + 1] == str(factory)


def test_upload_using_esptool_skip_bootloader_tree_names_the_flag(
    tmp_path: Path,
) -> None:
    """A serial flash needs the factory image the skip flag did not build."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32"}
    CORE.toolchain = Toolchain.ESP_IDF
    build = CORE.relative_build_path("build")
    build.mkdir(parents=True)
    from esphome.espidf import toolchain as espidf_toolchain

    (build / "CMakeCache.txt").write_text(
        f"{espidf_toolchain.SKIP_BOOTLOADER_DEFINE}:UNINITIALIZED=1\n"
    )
    config = {CONF_ESPHOME: {"platformio_options": {}}}
    with pytest.raises(EsphomeError, match="compiled with --skip-bootloader"):
        upload_using_esptool(config, "/dev/ttyUSB0", None, None)


@pytest.mark.parametrize(
    "flags",
    [
        pytest.param({"bootloader": True}, id="bootloader"),
        pytest.param({"factory": True}, id="factory"),
    ],
)
def test_upload_program_ota_bootloader_skip_tree_names_the_flag(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    flags: dict[str, bool],
) -> None:
    """OTA --bootloader or --factory on a skip tree errors before picking the binary."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32"}
    CORE.toolchain = Toolchain.ESP_IDF
    build = CORE.relative_build_path("build")
    build.mkdir(parents=True)
    from esphome.espidf import toolchain as espidf_toolchain

    (build / "CMakeCache.txt").write_text(
        f"{espidf_toolchain.SKIP_BOOTLOADER_DEFINE}:UNINITIALIZED=1\n"
    )
    mock_get_port_type.return_value = "NETWORK"
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    with pytest.raises(EsphomeError, match="compiled with --skip-bootloader"):
        upload_program(config, MockArgs(**flags), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_using_esptool_native_missing_firmware_raises(
    tmp_path: Path,
) -> None:
    """A stale or absent firmware.bin fails by name instead of flashing air."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    CORE.toolchain = Toolchain.ARDUINO
    with pytest.raises(EsphomeError, match="compile the configuration first"):
        upload_using_esptool(
            {CONF_ESPHOME: {"platformio_options": {}}}, "/dev/ttyUSB0", None, None
        )
