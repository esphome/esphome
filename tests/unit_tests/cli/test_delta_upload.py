"""Tests for esphome.cli.delta_upload and the delta steps of esphome.cli.upload."""

from __future__ import annotations

from contextlib import AbstractContextManager, nullcontext
import logging
from pathlib import Path
import sys
from typing import Any
from unittest.mock import Mock, patch

import pytest

from esphome.__main__ import upload_program
from esphome.const import (
    CONF_ESPHOME,
    CONF_OTA,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_WEB_SERVER,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
)
from esphome.core import CORE, EsphomeError
from esphome.espota2 import (
    OTA_TYPE_UPDATE_APP,
    OTA_TYPE_UPDATE_APP_DELTA,
    OTA_TYPE_UPDATE_PARTITION_TABLE,
    OTADeltaRefused,
)
from esphome.types import ConfigType
from tests.unit_tests.test_main import MockArgs, _make_partition_table_bytes, setup_core

DELTA_CONFIG = {
    CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, "allow_delta": True}]
}
DELTA_PARTITION_CONFIG = {
    CONF_OTA: [
        {
            CONF_PLATFORM: CONF_ESPHOME,
            CONF_PORT: 3232,
            "allow_delta": True,
            "allow_partition_access": True,
        }
    ]
}
DELTA_WEB_SERVER_CONFIG = {
    CONF_OTA: [*DELTA_CONFIG[CONF_OTA], {CONF_PLATFORM: CONF_WEB_SERVER}],
    CONF_WEB_SERVER: {CONF_PORT: 80},
}
# An upload's result and the delta base it leaves: only a finished upload replaces it
UPLOAD_RESULT_AND_BASE = pytest.mark.parametrize(
    ("result", "saved"),
    [((0, "192.168.1.100"), b"new image"), ((1, None), b"old image")],
    ids=["success", "failure"],
)


@pytest.fixture
def esp32_firmware(tmp_path: Path, mock_get_port_type: Mock) -> Path:
    """An esp32 device on the network, and the firmware image a build left."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    firmware = CORE.firmware_bin
    firmware.parent.mkdir(parents=True, exist_ok=True)
    firmware.write_bytes(b"new image")
    return firmware


@pytest.mark.parametrize(
    ("outcome", "expectation"),
    [
        pytest.param(
            {"return_value": (0, "192.168.1.100")}, nullcontext(), id="success"
        ),
        pytest.param(
            {"side_effect": EsphomeError("upload failed")},
            pytest.raises(EsphomeError, match="upload failed"),
            id="failure",
        ),
    ],
)
def test_upload_program_delta_sends_a_patch_and_removes_it(
    mock_run_ota: Mock,
    esp32_firmware: Path,
    tmp_path: Path,
    outcome: dict[str, Any],
    expectation: AbstractContextManager[Any],
) -> None:
    """--delta-from sends the patch as type 0x03 and deletes the temporary patch, also when the upload fails."""
    sent: dict[str, Any] = {}

    def _run_ota(*args: Any, **kwargs: Any) -> tuple[int, str]:
        sent["path"] = args[3]
        sent["bytes"] = args[3].read_bytes()
        return Mock(**outcome)()

    mock_run_ota.side_effect = _run_ota
    base = tmp_path / "base.bin"
    with (
        patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH") as make,
        expectation,
    ):
        upload_program(DELTA_CONFIG, MockArgs(delta_from=str(base)), ["192.168.1.100"])

    make.assert_called_once_with(base, esp32_firmware)
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP_DELTA
    assert sent["bytes"] == b"PATCH"
    assert not sent["path"].exists()


def test_upload_program_without_allow_delta_skips_all_delta_work(
    mock_run_ota: Mock,
    esp32_firmware: Path,
    tmp_path: Path,
) -> None:
    """Without allow_delta the upload is the plain one: no patch modules imported and no base kept."""
    mock_run_ota.return_value = (0, "192.168.1.100")
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    delta_modules = (
        "esphome.cli.delta_upload",
        "esphome.cli.delta_patch",
        "bsdiff4",
        "bsdiff4.core",
        "heatshrink2",
    )

    with patch.dict(sys.modules):
        for name in delta_modules:
            sys.modules.pop(name, None)
        exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])
        imported = [name for name in delta_modules if name in sys.modules]

    assert exit_code == 0
    assert imported == []
    assert mock_run_ota.call_args.args[3] == esp32_firmware
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP
    assert not _saved_base(tmp_path).exists()


@pytest.mark.parametrize(
    ("platform", "port_type", "config", "options", "match"),
    [
        pytest.param(
            PLATFORM_ESP32,
            "SERIAL",
            DELTA_CONFIG,
            {},
            "--delta-from works only",
            id="serial",
        ),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            DELTA_WEB_SERVER_CONFIG,
            {"ota_platform": CONF_WEB_SERVER},
            "--delta-from works only",
            id="web_server",
        ),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]},
            {},
            "allow_delta: true",
            id="no_allow_delta",
        ),
        pytest.param(
            PLATFORM_BK72XX,
            "NETWORK",
            {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]},
            {},
            "allow_delta: true",
            id="not_esp32",
        ),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            DELTA_PARTITION_CONFIG,
            {"partition_table": True},
            "for app updates only",
            id="partition_table",
        ),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            DELTA_PARTITION_CONFIG,
            {"bootloader": True},
            "for app updates only",
            id="bootloader",
        ),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            DELTA_PARTITION_CONFIG,
            {"factory": True},
            "for app updates only",
            id="factory",
        ),
    ],
)
def test_upload_program_delta_from_refused(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    platform: str,
    port_type: str,
    config: ConfigType,
    options: dict[str, Any],
    match: str,
) -> None:
    """--delta-from where no patch can be sent is refused instead of sending the full image."""
    setup_core(platform=platform, tmp_path=tmp_path)
    mock_get_port_type.return_value = port_type

    with pytest.raises(EsphomeError, match=match):
        upload_program(
            config, MockArgs(delta_from="base.bin", **options), ["192.168.1.100"]
        )
    mock_run_ota.assert_not_called()
    mock_run_web_server_ota.assert_not_called()
    mock_upload_using_esptool.assert_not_called()


def _saved_base(tmp_path: Path) -> Path:
    """The default delta_base: beside the storage JSON, outside the build folder."""
    return tmp_path / ".esphome" / "storage" / "test.yaml.last-installed.ota.bin"


def _write_saved_base(tmp_path: Path, data: bytes) -> None:
    base = _saved_base(tmp_path)
    base.parent.mkdir(parents=True, exist_ok=True)
    base.write_bytes(data)


def test_upload_program_delta_base_saved_after_a_full_upload(
    mock_run_ota: Mock,
    esp32_firmware: Path,
    tmp_path: Path,
) -> None:
    """With allow_delta and no saved base, the full image goes and becomes the next base."""
    mock_run_ota.return_value = (0, "192.168.1.100")

    with patch("esphome.cli.delta_patch.make_patch") as make:
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    make.assert_not_called()
    assert mock_run_ota.call_args.args[3] == esp32_firmware
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP
    assert _saved_base(tmp_path).read_bytes() == b"new image"
    assert CORE.build_path not in _saved_base(tmp_path).parents


@UPLOAD_RESULT_AND_BASE
def test_upload_program_delta_base_used_automatically(
    mock_run_ota: Mock,
    esp32_firmware: Path,
    tmp_path: Path,
    result: tuple[int, str | None],
    saved: bytes,
) -> None:
    """A saved base turns the next upload into a patch."""
    _write_saved_base(tmp_path, b"old image")
    mock_run_ota.return_value = result

    with patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH") as make:
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == result[0]
    make.assert_called_once_with(_saved_base(tmp_path), esp32_firmware)
    assert mock_run_ota.call_count == 1
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP_DELTA
    assert _saved_base(tmp_path).read_bytes() == saved


def test_upload_program_delta_refused_falls_back_to_the_full_image(
    mock_run_ota: Mock,
    esp32_firmware: Path,
    tmp_path: Path,
) -> None:
    """A device that refuses the patch made from the saved base gets the full image in the same run."""
    _write_saved_base(tmp_path, b"old image")
    mock_run_ota.side_effect = [
        OTADeltaRefused("made for another firmware"),
        (0, "192.168.1.100"),
    ]

    with patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    types = [c.args[4] for c in mock_run_ota.call_args_list]
    assert types == [OTA_TYPE_UPDATE_APP_DELTA, OTA_TYPE_UPDATE_APP]
    assert mock_run_ota.call_args.args[3] == esp32_firmware
    assert _saved_base(tmp_path).read_bytes() == b"new image"


@pytest.mark.usefixtures("esp32_firmware")
@pytest.mark.parametrize(
    ("target", "error"),
    [
        pytest.param(
            "esphome.cli.delta_patch.make_patch",
            EsphomeError("bad base"),
            id="bad_base",
        ),
        pytest.param(
            "esphome.cli.delta_patch.make_patch", ImportError("no bsdiff4"), id="import"
        ),
        pytest.param("esphome.cli.delta_patch.make_patch", MemoryError(), id="memory"),
        pytest.param("esphome.cli.delta_patch.make_patch", OSError(), id="os"),
        pytest.param(
            "esphome.cli.delta_upload.tempfile.TemporaryDirectory",
            OSError("no space left"),
            id="no_temp_folder",
        ),
    ],
)
def test_upload_program_delta_unusable_base_falls_back(
    mock_run_ota: Mock,
    tmp_path: Path,
    target: str,
    error: Exception,
) -> None:
    """A saved base no patch can be made from, or no temporary folder, means a full upload, not an error."""
    _write_saved_base(tmp_path, b"base")
    mock_run_ota.return_value = (0, "192.168.1.100")

    with (
        patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH"),
        patch(target, side_effect=error),
    ):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_count == 1
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_delta_from_refused_does_not_fall_back(
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """A patch asked for with --delta-from fails instead of quietly sending the full image."""
    mock_run_ota.side_effect = OTADeltaRefused("made for another firmware")

    with patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(
            DELTA_CONFIG, MockArgs(delta_from="base.bin"), ["192.168.1.100"]
        )

    assert exit_code == 1
    assert mock_run_ota.call_count == 1
    assert not _saved_base(tmp_path).exists()


@pytest.mark.usefixtures("esp32_firmware")
@UPLOAD_RESULT_AND_BASE
def test_upload_program_web_server_upload_keeps_the_delta_base(
    mock_run_web_server_ota: Mock,
    tmp_path: Path,
    result: tuple[int, str | None],
    saved: bytes,
) -> None:
    """A web_server upload that succeeds becomes the base of the next native patch."""
    _write_saved_base(tmp_path, b"old image")
    mock_run_web_server_ota.return_value = result

    exit_code, _ = upload_program(
        DELTA_WEB_SERVER_CONFIG,
        MockArgs(ota_platform=CONF_WEB_SERVER),
        ["192.168.1.100"],
    )

    assert exit_code == result[0]
    assert _saved_base(tmp_path).read_bytes() == saved


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_delta_base_option_sets_the_path(
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """delta_base is relative to the configuration folder."""
    mock_run_ota.return_value = (0, "192.168.1.100")
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_delta": True,
                "delta_base": "ota/kitchen.ota.bin",
            }
        ]
    }

    upload_program(config, MockArgs(), ["192.168.1.100"])

    saved = CORE.relative_config_path("ota/kitchen.ota.bin")
    assert saved.read_bytes() == b"new image"
    assert not _saved_base(tmp_path).exists()


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_delta_from_bad_base_fails(mock_run_ota: Mock) -> None:
    """A --delta-from base no patch can be made from is an error, not a quiet full upload."""
    with (
        patch(
            "esphome.cli.delta_patch.make_patch", side_effect=EsphomeError("bad base")
        ),
        pytest.raises(EsphomeError, match="bad base"),
    ):
        upload_program(DELTA_CONFIG, MockArgs(delta_from="base.bin"), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


@pytest.mark.usefixtures("esp32_firmware")
@pytest.mark.parametrize(
    ("target", "error"),
    [
        (
            "esphome.cli.delta_patch.make_patch",
            ImportError("No module named 'bsdiff4'"),
        ),
        (
            "esphome.cli.delta_upload.tempfile.TemporaryDirectory",
            OSError("no space left"),
        ),
    ],
    ids=["missing_dependency", "no_temp_folder"],
)
def test_upload_program_delta_from_patch_error_is_an_esphome_error(
    mock_run_ota: Mock,
    target: str,
    error: Exception,
) -> None:
    """With --delta-from, a missing dependency or full temp folder is an upload error, not a traceback."""
    with (
        patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH"),
        patch(target, side_effect=error),
        pytest.raises(EsphomeError, match="Could not make the delta patch") as exc,
    ):
        upload_program(DELTA_CONFIG, MockArgs(delta_from="base.bin"), ["192.168.1.100"])
    assert exc.value.__cause__ is error
    mock_run_ota.assert_not_called()


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_allow_delta_partition_table_is_sent_as_is(
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """With allow_delta on, a partition table upload is unchanged and does not become the delta base."""
    mock_run_ota.return_value = (0, "192.168.1.100")
    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())
    args = MockArgs(file=str(partition_file), partition_table=True)

    assert upload_program(DELTA_PARTITION_CONFIG, args, ["192.168.1.100"])[0] == 0
    assert mock_run_ota.call_args.args[3] == partition_file
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_PARTITION_TABLE
    assert not _saved_base(tmp_path).exists()


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_delta_base_is_the_uploaded_file(
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Uploading the saved base itself with --file succeeds and leaves it in place."""
    _write_saved_base(tmp_path, b"saved image")
    base = _saved_base(tmp_path)
    mock_run_ota.return_value = (0, "192.168.1.100")

    with patch("esphome.cli.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(
            DELTA_CONFIG, MockArgs(file=str(base)), ["192.168.1.100"]
        )

    assert exit_code == 0
    assert base.read_bytes() == b"saved image"


@pytest.mark.usefixtures("esp32_firmware")
def test_upload_program_delta_base_write_failure_is_a_warning(
    mock_run_ota: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The device already runs the new image, so a failed save only warns."""
    mock_run_ota.return_value = (0, "192.168.1.100")

    with (
        patch("shutil.copyfile", side_effect=OSError(28, "No space left on device")),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert "Could not keep" in caplog.text
