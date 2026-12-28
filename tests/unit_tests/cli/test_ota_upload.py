"""Tests for esphome.cli.ota_upload."""

from __future__ import annotations

from collections.abc import Callable
import logging
from pathlib import Path
from typing import Any
from unittest.mock import Mock, call, patch

import pytest

from esphome.__main__ import upload_program
from esphome.cli.ota_upload import (
    OTA_REBOOT_WAIT_SECONDS,
    validate_esp_image,
    validate_partition_table_binary,
)
from esphome.components.esp32 import KEY_ESP32
from esphome.const import (
    CONF_API,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_KEY,
    CONF_OTA,
    CONF_PLATFORM,
    CONF_PORT,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
)
from esphome.core import CORE, EsphomeError
from esphome.types import ConfigType
from esphome.upload_targets import PortType
from tests.unit_tests.test_main import (
    MockArgs,
    _make_bootloader_bytes,
    _make_partition_table_bytes,
    setup_core,
)


def test_validate_partition_table_binary_accepts_valid(tmp_path: Path) -> None:
    f = tmp_path / "partitions.bin"
    f.write_bytes(_make_partition_table_bytes())
    validate_partition_table_binary(f)


_PARTITION_FIXTURE_DIR = Path(__file__).parent.parent / "fixtures" / "partition_tables"


@pytest.mark.parametrize(
    "fixture",
    [
        # Stock ESP-IDF gen_esp32part.py output for an ESPHome build.
        "esphome_default.bin",
        # ESP-IDF Hello-world example partition table (vendored from espressif/esp-serial-flasher).
        "esp_idf_hello_world.bin",
        # Partition table shipped with esphome_dashboard's prebuilt firmware.
        "esphome_dashboard_firmware.bin",
    ],
)
def test_validate_partition_table_binary_accepts_real_binaries(fixture: str) -> None:
    """Real-world partition-table binaries from ESP-IDF / ESPHome tooling pass validation."""
    validate_partition_table_binary(_PARTITION_FIXTURE_DIR / fixture)


def test_validate_partition_table_binary_rejects_wrong_size(tmp_path: Path) -> None:
    f = tmp_path / "partitions.bin"
    f.write_bytes(b"\xaa\x50" + b"\xff" * 100)
    with pytest.raises(EsphomeError, match="wrong size"):
        validate_partition_table_binary(f)


def test_validate_partition_table_binary_rejects_wrong_magic(tmp_path: Path) -> None:
    data = bytearray(_make_partition_table_bytes())
    data[0] = 0x00
    data[1] = 0x00
    f = tmp_path / "partitions.bin"
    f.write_bytes(bytes(data))
    with pytest.raises(EsphomeError, match="partition magic"):
        validate_partition_table_binary(f)


def test_validate_partition_table_binary_rejects_missing_md5(tmp_path: Path) -> None:
    data = bytearray(_make_partition_table_bytes())
    data[32] = 0xFF
    data[33] = 0xFF
    f = tmp_path / "partitions.bin"
    f.write_bytes(bytes(data))
    with pytest.raises(EsphomeError, match="missing the MD5 checksum entry"):
        validate_partition_table_binary(f)


FACTORY_OTA_CONFIG = {
    CONF_OTA: [
        {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, "allow_partition_access": True}
    ]
}


def _write_factory_artifacts(tmp_path: Path) -> None:
    """An ESP32 target with valid bootloader, partition table and app images."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    for binary, data in (
        (CORE.bootloader_bin, _make_bootloader_bytes()),
        (CORE.partition_table_bin, _make_partition_table_bytes()),
        (CORE.firmware_bin, bytes([0xE9]) + b"app"),
    ):
        binary.parent.mkdir(parents=True, exist_ok=True)
        binary.write_bytes(data)


def _corrupt_partition_table_bytes() -> bytes:
    """A partition table whose stored MD5 no longer matches its first entry."""
    data = bytearray(_make_partition_table_bytes())
    data[2] ^= 0x01
    return bytes(data)


def test_validate_partition_table_binary_rejects_bad_md5(tmp_path: Path) -> None:
    f = tmp_path / "partitions.bin"
    f.write_bytes(_corrupt_partition_table_bytes())
    with pytest.raises(EsphomeError, match="MD5 checksum does not match"):
        validate_partition_table_binary(f)


@pytest.mark.parametrize(
    "flags",
    [{"partition_table": True}, {"factory": True}],
    ids=["partition_table", "factory"],
)
def test_upload_program_rejects_bad_partition_md5_before_any_write(
    tmp_path: Path, mock_run_ota: Mock, flags: dict[str, bool]
) -> None:
    """A partition table with a wrong MD5 is refused before anything is sent."""
    _write_factory_artifacts(tmp_path)
    CORE.partition_table_bin.write_bytes(_corrupt_partition_table_bytes())
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        pytest.raises(EsphomeError, match="MD5 checksum does not match"),
    ):
        upload_program(FACTORY_OTA_CONFIG, MockArgs(**flags), ["1.2.3.4"])
    mock_run_ota.assert_not_called()


def test_validate_partition_table_binary_missing_file(tmp_path: Path) -> None:
    with pytest.raises(EsphomeError, match="Cannot read partition table file"):
        validate_partition_table_binary(tmp_path / "does-not-exist.bin")


@pytest.mark.parametrize(
    ("kind", "name"), [("bootloader", "Bootloader"), ("app image", "App image")]
)
@pytest.mark.parametrize(
    ("write", "error"),
    [
        pytest.param(
            lambda f: f.write_bytes(b"\x00app"),
            "{name} file '{path}' does not start with the expected image header "
            "magic 0xE9 (got 0x00). This file does not look like an ESP32 {kind}.",
            id="wrong_magic",
        ),
        pytest.param(
            lambda f: f.write_bytes(b""),
            "{name} file '{path}' is empty. "
            "This file does not look like an ESP32 {kind}.",
            id="empty",
        ),
        pytest.param(
            lambda f: None, "Cannot read {kind} file '{path}': ", id="missing"
        ),
    ],
)
def test_validate_esp_image_rejects(
    tmp_path: Path,
    kind: str,
    name: str,
    write: Callable[[Path], object],
    error: str,
) -> None:
    """The bootloader and the app image share one check and its messages."""
    f = tmp_path / "image.bin"
    write(f)
    with pytest.raises(EsphomeError) as err:
        validate_esp_image(f, kind)
    assert str(err.value).startswith(error.format(name=name, kind=kind, path=f))


@pytest.mark.parametrize("kind", ["bootloader", "app image"])
def test_validate_esp_image_accepts_an_esp_image(tmp_path: Path, kind: str) -> None:
    f = tmp_path / "image.bin"
    f.write_bytes(_make_bootloader_bytes())
    validate_esp_image(f, kind)


def _factory_upload(
    tmp_path: Path, results: list[tuple[int, str | None] | BaseException]
) -> tuple[tuple[int, str | None], list[tuple[Path, int, list[str]]], list[float]]:
    """Run upload_program with --factory against a scripted run_ota; an exception
    in the script is raised by that step."""
    _write_factory_artifacts(tmp_path)
    sleeps: list[float] = []
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        patch("esphome.espota2.run_ota", side_effect=results) as run_ota,
        patch("time.sleep", side_effect=sleeps.append),
    ):
        result = upload_program(FACTORY_OTA_CONFIG, MockArgs(factory=True), ["1.2.3.4"])
    sent = [(c.args[3], c.args[4], c.args[0]) for c in run_ota.call_args_list]
    return result, sent, sleeps


def _signed_ota_config(**signed: Any) -> ConfigType:
    return {
        **FACTORY_OTA_CONFIG,
        KEY_ESP32: {
            "framework": {
                "advanced": {
                    "signed_ota_verification": {"signing_scheme": "rsa3072", **signed}
                }
            }
        },
    }


@pytest.mark.parametrize(
    "config",
    [
        pytest.param(FACTORY_OTA_CONFIG, id="unsigned"),
        pytest.param(_signed_ota_config(signing_key="key.pem"), id="signed_by_build"),
    ],
)
def test_upload_program_factory_sends_each_image_through_run_ota(
    tmp_path: Path, mock_run_ota: Mock, config: ConfigType
) -> None:
    """Each step sends its own image and OTA type after waiting for the reboot, and
    later steps stay on the address the first one reached. A build that signs the
    app itself is sent the same way."""
    from esphome import espota2

    _write_factory_artifacts(tmp_path)
    mock_run_ota.return_value = (0, "5.6.7.8")
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        patch("time.sleep") as sleep,
    ):
        result = upload_program(config, MockArgs(factory=True), ["1.2.3.4", "5.6.7.8"])
    assert result == (0, "5.6.7.8")
    assert [c.kwargs["flag_name"] for c in mock_run_ota.call_args_list] == [
        "--factory"
    ] * 3
    assert [
        (c.args[0], c.args[1], c.args[3], c.args[4])
        for c in mock_run_ota.call_args_list
    ] == [
        (
            ["1.2.3.4", "5.6.7.8"],
            3232,
            CORE.bootloader_bin,
            espota2.OTA_TYPE_UPDATE_BOOTLOADER,
        ),
        (
            ["5.6.7.8"],
            3232,
            CORE.partition_table_bin,
            espota2.OTA_TYPE_UPDATE_PARTITION_TABLE,
        ),
        (["5.6.7.8"], 3232, CORE.firmware_bin, espota2.OTA_TYPE_UPDATE_APP),
    ]
    assert sleep.call_args_list == [call(OTA_REBOOT_WAIT_SECONDS)] * 2


@pytest.mark.parametrize(
    ("results", "step", "done"),
    [
        pytest.param([(1, None)], "bootloader", "nothing", id="bootloader"),
        pytest.param(
            [(0, "1.2.3.4"), (1, None)],
            "partition table",
            "bootloader",
            id="partition_table",
        ),
    ],
)
def test_upload_program_factory_stops_on_a_failed_step(
    results: list[tuple[int, str | None]],
    step: str,
    done: str,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A failed step aborts the remaining ones, says what was written, and returns its exit code."""
    with caplog.at_level(logging.INFO):
        result, sent, sleeps = _factory_upload(tmp_path, results)
    assert result == (1, None)
    assert len(sent) == len(results)
    assert sleeps == [OTA_REBOOT_WAIT_SECONDS] * (len(results) - 1)
    assert (
        f"--factory stopped at the {step} step, which may have changed flash; "
        f"completed before it: {done}"
    ) in caplog.text


@pytest.mark.parametrize(
    "error",
    [EsphomeError("upload failed"), KeyboardInterrupt()],
    ids=["esphome_error", "keyboard_interrupt"],
)
def test_upload_program_factory_warns_when_a_step_raises(
    error: BaseException, tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A step that raises still says what was written before it, then re-raises."""
    with caplog.at_level(logging.INFO), pytest.raises(type(error)):
        _factory_upload(tmp_path, [(0, "1.2.3.4"), error])
    assert (
        "--factory stopped at the partition table step, which may have changed flash; "
        "completed before it: bootloader"
    ) in caplog.text


def test_upload_program_factory_rejects_file(tmp_path: Path) -> None:
    """--factory sends the build's images itself; --file would change what a step
    sends. argparse refuses --bootloader and --partition-table with it."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        pytest.raises(
            EsphomeError,
            match="--factory uploads the complete image itself and cannot be "
            "combined with --file",
        ),
    ):
        upload_program(
            FACTORY_OTA_CONFIG, MockArgs(factory=True, file="factory.bin"), ["h"]
        )


@pytest.mark.parametrize("platform", [PLATFORM_ESP8266, "rp2040", "nrf52"])
def test_upload_program_factory_is_esp32_only(tmp_path: Path, platform: str) -> None:
    """Other platforms have no bootloader or partition table to send; they are
    rejected before any platform upload hook runs."""
    setup_core(platform=platform, tmp_path=tmp_path)
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        pytest.raises(EsphomeError, match="--factory is only supported on ESP32"),
    ):
        upload_program(FACTORY_OTA_CONFIG, MockArgs(factory=True), ["h"])


@pytest.mark.parametrize(
    ("damage", "match"),
    [
        pytest.param(
            lambda: Path(CORE.partition_table_bin).unlink(),
            "Cannot read partition table",
            id="missing_partition_table",
        ),
        pytest.param(
            lambda: Path(CORE.firmware_bin).unlink(),
            "Cannot read app image file",
            id="missing_app",
        ),
        pytest.param(
            lambda: CORE.firmware_bin.write_bytes(b"\x00app"),
            "does not look like an ESP32 app image",
            id="bad_app",
        ),
    ],
)
def test_upload_program_factory_checks_images_before_any_write(
    tmp_path: Path,
    mock_run_ota: Mock,
    damage: Callable[[], object],
    match: str,
) -> None:
    """Every image is checked before the first step runs."""
    _write_factory_artifacts(tmp_path)
    damage()
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        pytest.raises(EsphomeError, match=match),
    ):
        upload_program(FACTORY_OTA_CONFIG, MockArgs(factory=True), ["1.2.3.4"])
    mock_run_ota.assert_not_called()


def test_upload_program_factory_reports_an_unreadable_app(
    tmp_path: Path, mock_run_ota: Mock
) -> None:
    """An app image that exists but cannot be opened is refused before any write."""
    _write_factory_artifacts(tmp_path)
    real_open = Path.open

    def open_or_fail(self: Path, *args: Any, **kwargs: Any) -> Any:
        if self == CORE.firmware_bin:
            raise PermissionError("denied")
        return real_open(self, *args, **kwargs)

    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        patch.object(Path, "open", open_or_fail),
        pytest.raises(EsphomeError, match="Cannot read app image file"),
    ):
        upload_program(FACTORY_OTA_CONFIG, MockArgs(factory=True), ["1.2.3.4"])
    mock_run_ota.assert_not_called()


@pytest.mark.parametrize(
    ("signed", "match"),
    [
        pytest.param(
            {},
            r"verifies externally signed OTA images\. Send the bootloader",
            id="external",
        ),
        pytest.param(
            {"verification_keys": ["a.pem", "b.pem"]},
            "The device also requires a signed bootloader",
            id="external_multi_key",
        ),
    ],
)
def test_upload_program_factory_rejects_external_signing(
    tmp_path: Path, mock_run_ota: Mock, signed: dict[str, Any], match: str
) -> None:
    """The build's app image is unsigned when the app is signed outside the build."""
    _write_factory_artifacts(tmp_path)
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        pytest.raises(EsphomeError, match=match),
    ):
        upload_program(
            _signed_ota_config(**signed), MockArgs(factory=True), ["1.2.3.4"]
        )
    mock_run_ota.assert_not_called()


def test_upload_program_factory_over_serial_is_a_plain_flash(
    tmp_path: Path,
    mock_check_permissions: Mock,
    mock_upload_using_esptool: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A serial flash already writes the complete factory image."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_upload_using_esptool.return_value = 0
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.SERIAL),
        caplog.at_level(logging.INFO),
    ):
        assert upload_program(
            FACTORY_OTA_CONFIG, MockArgs(factory=True), ["/dev/ttyUSB0"]
        ) == (0, "/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once()
    assert "already flashes the complete factory image" in caplog.text


def test_upload_program_factory_resolves_mqtt_devices(tmp_path: Path) -> None:
    """MQTT names resolve to addresses before the factory steps run."""
    _write_factory_artifacts(tmp_path)
    with (
        patch("esphome.__main__.get_port_type", return_value="MQTTIP"),
        patch("esphome.__main__._resolve_network_devices", return_value=["10.0.0.5"]),
        patch("esphome.espota2.run_ota", return_value=(0, "10.0.0.5")) as run_ota,
        patch("time.sleep"),
    ):
        result = upload_program(FACTORY_OTA_CONFIG, MockArgs(factory=True), ["MQTTIP"])
    assert result == (0, "10.0.0.5")
    assert [c.args[0] for c in run_ota.call_args_list] == [["10.0.0.5"]] * 3


def test_upload_program_factory_resolves_credentials_once(
    tmp_path: Path, mock_run_ota: Mock
) -> None:
    """The OTA port and key are worked out once and every step sends with them."""
    from esphome.components import noise

    _write_factory_artifacts(tmp_path)
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {**FACTORY_OTA_CONFIG, CONF_API: {CONF_ENCRYPTION: {CONF_KEY: key}}}
    mock_run_ota.return_value = (0, "1.2.3.4")
    with (
        patch("esphome.__main__.get_port_type", return_value=PortType.NETWORK),
        patch.object(
            noise, "static_encryption_key", wraps=noise.static_encryption_key
        ) as resolve_key,
        patch("time.sleep"),
    ):
        assert upload_program(config, MockArgs(factory=True), ["1.2.3.4"]) == (
            0,
            "1.2.3.4",
        )
    resolve_key.assert_called_once()
    assert [
        (c.args[1], c.args[5], c.kwargs["plaintext_fallback"])
        for c in mock_run_ota.call_args_list
    ] == [(3232, key, True)] * 3
