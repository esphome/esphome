"""Tests for the bhi260ap motion platform configuration and firmware download."""

from __future__ import annotations

import hashlib
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.bhi260ap import motion as bhi
from esphome.core import ID, TimePeriodMilliseconds
from esphome.external_files import RemoteFile

URL = "https://example.com/fw.bin"
FIRMWARE = bhi.FIRMWARE_MAGIC + bytes(62)


@pytest.fixture
def download(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setenv("ESPHOME_DATA_DIR", str(tmp_path))
    monkeypatch.setattr(
        bhi.external_files, "download_content", lambda url, path: FIRMWARE
    )


@pytest.mark.parametrize(
    ("data", "message"),
    [
        (b"", "Not a BHI260AP firmware"),
        (bytes(64), "Not a BHI260AP firmware"),
        (FIRMWARE + b"\x00", "length is incorrect"),
        (bhi.FIRMWARE_MAGIC + bytes(bhi.MAX_FIRMWARE_SIZE + 2), "length is incorrect"),
    ],
)
def test_bad_firmware_file(tmp_path: Path, data: bytes, message: str) -> None:
    path = tmp_path / "fw.bin"
    path.write_bytes(data)
    with pytest.raises(cv.Invalid, match=message):
        bhi.FIRMWARE_SCHEMA({"file": str(path)})


def test_firmware_file(tmp_path: Path) -> None:
    path = tmp_path / "fw.bin"
    path.write_bytes(FIRMWARE)
    assert bhi._firmware_path(bhi.FIRMWARE_SCHEMA({"file": str(path)})) == path
    with pytest.raises(cv.Invalid, match="only for a 'url'"):
        bhi.FIRMWARE_SCHEMA({"file": str(path), "sha256": "00"})


def test_firmware_needs_one_source() -> None:
    with pytest.raises(cv.Invalid):
        bhi.FIRMWARE_SCHEMA({})
    with pytest.raises(cv.Invalid):
        bhi.FIRMWARE_SCHEMA({"url": URL, "file": "fw.bin"})


@pytest.mark.usefixtures("download")
def test_firmware_checksum() -> None:
    good = {"url": URL, "sha256": hashlib.sha256(FIRMWARE).hexdigest().upper()}
    assert bhi.FIRMWARE_SCHEMA(good) == good
    with pytest.raises(cv.Invalid, match="SHA-256 mismatch"):
        bhi.FIRMWARE_SCHEMA({"url": URL, "sha256": "00" * 32})


@pytest.mark.usefixtures("download")
def test_firmware_without_checksum_warns(caplog: pytest.LogCaptureFixture) -> None:
    bhi.FIRMWARE_SCHEMA({"url": URL})
    assert "it is not checked" in caplog.text


@pytest.mark.usefixtures("download")
def test_prefetch() -> None:
    default_url = bhi.DEFAULT_FIRMWARE["url"]
    entries = [{}, {"firmware": {"url": URL}}, {"firmware": {"file": "fw.bin"}}]
    assert list(bhi.PREFETCH_FILES(entries)) == [
        [
            RemoteFile(default_url, bhi._cache_path(default_url)),
            RemoteFile(URL, bhi._cache_path(URL)),
        ]
    ]


@pytest.mark.parametrize(
    ("frequency", "interval", "limit", "warns"),
    [
        (50000, 100, 138, False),
        (50000, 5, 138, True),
        (400000, 5, 400, False),
        (None, 100, 138, False),
        (None, 5, 138, True),
    ],
)
def test_sample_rate_limit(
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
    frequency: int | None,
    interval: int,
    limit: int,
    warns: bool,
) -> None:
    bus = {} if frequency is None else {"frequency": frequency}
    monkeypatch.setattr(bhi.fv, "get_declaring_config", lambda bus_id: bus)
    bhi.FINAL_VALIDATE_SCHEMA(
        {
            "id": ID("imu"),
            "i2c_id": ID("bus"),
            "update_interval": TimePeriodMilliseconds(milliseconds=interval),
        }
    )
    assert bhi._get_data().sample_rate_limits == {"imu": limit}
    assert ("samples per second" in caplog.text) == warns
