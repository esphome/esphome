"""Tests for the build-time checks of espdl_runtime."""

import pytest

from esphome.components import espdl_runtime
import esphome.config_validation as cv

BLOCK = b"EDL2\0\0\0\0 layout ==> (N/16) "
PLAIN = b"EDL2\0\0\0\0 layout ==> NHWC "


@pytest.mark.parametrize("magic", [b"EDL1", b"EDL2"])
def test_check_header_accepts_a_model(magic: bytes) -> None:
    espdl_runtime._check_header(magic + bytes(12))


@pytest.mark.parametrize(
    ("data", "match"),
    [
        (b"TFL3" + bytes(12), "Not an ESP-DL model"),
        (b"PDL2" + bytes(12), "Not an ESP-DL model"),
        (b"EDL2", "Not an ESP-DL model"),
        (b"EDL2\x01" + bytes(11), "Encrypted"),
    ],
)
def test_check_header_rejects(data: bytes, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime._check_header(data)


@pytest.mark.parametrize(
    ("data", "variant"), [(BLOCK, "ESP32S3"), (BLOCK, "ESP32P4"), (PLAIN, "ESP32")]
)
def test_check_chip_accepts_a_matching_export(data: bytes, variant: str) -> None:
    espdl_runtime._check_chip(data, variant)


@pytest.mark.parametrize(
    ("data", "variant", "match"),
    [
        (PLAIN, "ESP32S3", "such as the ESP32, not for the ESP32S3"),
        (BLOCK, "ESP32", "for the ESP32-S3 or ESP32-P4, not for the ESP32"),
        (PLAIN, "ESP32H2", "does not support"),
    ],
)
def test_check_chip_rejects(data: bytes, variant: str, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime._check_chip(data, variant)


@pytest.mark.parametrize(
    ("source_type", "idf", "match"),
    [
        ("filesystem", cv.Version(5, 5, 0), "filesystem is not supported"),
        ("local", cv.Version(5, 3, 0), "requires ESP-IDF 5.4"),
        ("local", cv.Version(5, 5, 0), None),
    ],
)
def test_final_validate(
    monkeypatch: pytest.MonkeyPatch,
    source_type: str,
    idf: cv.Version,
    match: str | None,
) -> None:
    monkeypatch.setattr(espdl_runtime.esp32, "idf_version", lambda: idf)
    monkeypatch.setattr(espdl_runtime.esp32, "get_esp32_variant", lambda: "ESP32S3")
    monkeypatch.setattr(
        espdl_runtime, "resolve_model_source", lambda _: (None, BLOCK + bytes(16))
    )
    config = {"model": {"type": source_type}}

    if match is None:
        espdl_runtime.final_validate(config)
        return
    with pytest.raises(cv.Invalid, match=match):
        espdl_runtime.final_validate(config)
