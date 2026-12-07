"""Tests for the tsdb configuration validators."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest
import yaml

import esphome.components
from esphome.components.tsdb import (
    CONF_COLUMNS,
    CONF_MAX_FILE_SIZE,
    CONF_NAME,
    CONF_OFFSET,
    CONF_PARTITION_SIZE,
    CONF_REQUIRE_TIME,
    CONF_SCALE_FACTOR,
    IDF_COMPONENTS,
    _final_validate,
    _validate_config,
    _validate_file_name,
    _validate_mount_point,
    _validate_partition_size,
    _validate_size,
)
import esphome.config_validation as cv
from esphome.const import CONF_TIME, CONF_TIME_ID
import esphome.final_validate as fv


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        (1024, 1024),
        ("1024", 1024),
        ("1024B", 1024),
        ("1KB", 1024),
        ("1kb", 1024),
        ("1KiB", 1024),
        ("2MB", 2 * 1024 * 1024),
        ("1.5KB", 1536),
        ("0.5KB", 512),
        ("0x40000", 0x40000),
        (" 3KB ", 3072),
    ],
)
def test_validate_size_accepts_units(value: object, expected: int) -> None:
    assert _validate_size(value) == expected


@pytest.mark.parametrize(
    "value",
    ["", "abc", "KB", "5GB", "10PB", "-1", "1.2.3", "1.1KB", "1.0001KB", "0.1MB"],
)
def test_validate_size_rejects_bad_text(value: str) -> None:
    with pytest.raises(cv.Invalid):
        _validate_size(value)


def test_validate_size_rejects_fractional_bytes() -> None:
    # 1.0001KB is 1024.1024 bytes; truncating it would silently store 1024.
    with pytest.raises(cv.Invalid, match="whole number of bytes"):
        _validate_size("1.0001KB")


def test_validate_size_rejects_bool_and_nonpositive() -> None:
    with pytest.raises(cv.Invalid):
        _validate_size(True)
    with pytest.raises(cv.Invalid):
        _validate_size(0)
    with pytest.raises(cv.Invalid):
        _validate_size(-5)
    assert _validate_size(0, allow_zero=True) == 0


def test_validate_partition_size_requires_4k_alignment() -> None:
    assert _validate_partition_size("64KB") == 64 * 1024
    with pytest.raises(cv.Invalid):
        _validate_partition_size("65KB")


def test_validate_partition_size_has_64k_floor() -> None:
    with pytest.raises(cv.Invalid):
        _validate_partition_size("8KB")


@pytest.mark.parametrize("value", ["spiffs", "littlefs", "/littlefs/"])
def test_validate_mount_point_rejects_relative_or_trailing(value: str) -> None:
    with pytest.raises(cv.Invalid):
        _validate_mount_point(value)


def test_validate_mount_point_accepts_absolute() -> None:
    assert _validate_mount_point("/littlefs") == "/littlefs"


@pytest.mark.parametrize("value", ["a/b.tsdb", "a\\b.tsdb"])
def test_validate_file_name_rejects_paths(value: str) -> None:
    with pytest.raises(cv.Invalid):
        _validate_file_name(value)


def test_validate_file_name_accepts_plain() -> None:
    assert _validate_file_name("history.tsdb") == "history.tsdb"


def _column(
    name: str = "temperature", scale_factor: float = 1.0, offset: float = 0.0
) -> dict:
    return {
        CONF_NAME: name,
        CONF_SCALE_FACTOR: scale_factor,
        CONF_OFFSET: offset,
    }


def _config(columns: list[dict] | None = None, **overrides: int) -> dict:
    config = {
        CONF_COLUMNS: [_column()] if columns is None else columns,
        CONF_PARTITION_SIZE: 512 * 1024,
        CONF_MAX_FILE_SIZE: 224 * 1024,
    }
    config.update(overrides)
    return config


@pytest.mark.parametrize("bad", [float("nan"), float("inf"), float("-inf")])
def test_validate_config_rejects_non_finite_scale_factor(bad: float) -> None:
    # A NaN scale reaches the int16 cast (undefined behaviour) and infinity is
    # emitted as the invalid C++ literal `inff`.
    with pytest.raises(cv.Invalid, match="scale_factor must be a finite number"):
        _validate_config(_config(columns=[_column(scale_factor=bad)]))


@pytest.mark.parametrize("bad", [float("nan"), float("inf"), float("-inf")])
def test_validate_config_rejects_non_finite_offset(bad: float) -> None:
    with pytest.raises(cv.Invalid, match="offset must be a finite number"):
        _validate_config(_config(columns=[_column(offset=bad)]))


def test_validate_config_rejects_a_file_budget_without_a_record() -> None:
    assert _validate_config(_config(max_file_size=4096))
    with pytest.raises(cv.Invalid, match="at least 4KB"):
        _validate_config(_config(max_file_size=4095))


def test_validate_config_rejects_zero_scale_factor() -> None:
    with pytest.raises(cv.Invalid, match="scale_factor must not be 0"):
        _validate_config(_config(columns=[_column(scale_factor=0.0)]))


def test_validate_config_rejects_duplicate_column_names() -> None:
    with pytest.raises(cv.Invalid, match="duplicate column name"):
        _validate_config(_config(columns=[_column("a"), _column("a")]))


def test_validate_config_accepts_finite_boundaries() -> None:
    config = _config(columns=[_column(scale_factor=1e300, offset=-1e300)])
    assert _validate_config(config) is config


def test_validate_config_limits_column_names_by_utf8_bytes() -> None:
    assert _validate_config(_config(columns=[_column("é" * 15 + "A")]))
    with pytest.raises(cv.Invalid, match="longer than 31 bytes"):
        _validate_config(_config(columns=[_column("é" * 16)]))


def test_validate_config_needs_room_for_a_second_copy_of_the_file() -> None:
    # (512KB - 16KB of metadata) / 2 = 248KB is the largest file that can be rewritten.
    assert _validate_config(_config(max_file_size=248 * 1024))
    with pytest.raises(cv.Invalid, match="must hold max_file_size twice"):
        _validate_config(_config(max_file_size=248 * 1024 + 1))


def test_idf_manifest_declares_the_engine_versions() -> None:
    """The clang-tidy project reads the manifest, so the pins must not drift."""
    manifest = Path(esphome.components.__file__).parent.parent / "idf_component.yml"
    deps = yaml.safe_load(manifest.read_text(encoding="utf-8"))["dependencies"]

    for name, version in IDF_COMPONENTS.items():
        assert deps[name]["version"] == version


def _with_full_config(full_config: dict, func: Callable[[], None]) -> None:
    token = fv.full_config.set(full_config)
    try:
        func()
    finally:
        fv.full_config.reset(token)


def test_final_validate_accepts_a_time_component() -> None:
    _with_full_config(
        {CONF_TIME: [{"platform": "sntp"}]},
        lambda: _final_validate({CONF_REQUIRE_TIME: True}),
    )


def test_final_validate_accepts_an_explicit_time_id() -> None:
    _with_full_config(
        {}, lambda: _final_validate({CONF_REQUIRE_TIME: True, CONF_TIME_ID: "clock"})
    )


def test_final_validate_accepts_require_time_off() -> None:
    _with_full_config({}, lambda: _final_validate({CONF_REQUIRE_TIME: False}))


def test_final_validate_rejects_require_time_without_a_time_source() -> None:
    # Without a time component the clock never reaches an epoch, so every
    # interval would be dropped for as long as the device runs.
    def check() -> None:
        with pytest.raises(cv.Invalid, match="require_time needs a time source"):
            _final_validate({CONF_REQUIRE_TIME: True})

    _with_full_config({}, check)
