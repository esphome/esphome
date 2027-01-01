"""Tests for the tsdb configuration validators."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest
import yaml

from esphome import core
import esphome.components
from esphome.components import tsdb
from esphome.components.filesystem import CONF_FILESYSTEM_ID
from esphome.components.tsdb import (
    CONF_COLUMNS,
    CONF_MAX_FILE_SIZE,
    CONF_MIN_FREE_BYTES,
    CONF_NAME,
    CONF_OFFSET,
    CONF_SCALE_FACTOR,
    CONF_SENSOR,
    DOMAIN,
    IDF_COMPONENTS,
    WEB_EXPORT_SCHEMA,
    _final_validate,
    _validate_aggregate_interval,
    _validate_aggregate_window,
    _validate_buffer_pool_size,
    _validate_column_name,
    _validate_config,
    _validate_file_name,
    _validate_memory,
    _validate_min_free_bytes,
    _validate_size,
)
from esphome.components.tsdb.sensor import (
    CONF_AVERAGE,
    CONF_COLUMN,
    CONF_MIN,
    _final_validate as _sensor_final_validate,
)
from esphome.components.tsdb.text_sensor import (
    _final_validate as _text_sensor_final_validate,
)
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACCURACY_DECIMALS,
    CONF_DEVICE_CLASS,
    CONF_ID,
    CONF_TIME,
    CONF_TIME_ID,
    CONF_UNIT_OF_MEASUREMENT,
)
from esphome.core import CORE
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


def test_validate_size_rejects_more_than_uint32() -> None:
    assert _validate_size(0xFFFFFFFF) == 0xFFFFFFFF
    with pytest.raises(cv.Invalid, match="larger than 4GB"):
        _validate_size("4096MB")


def test_validate_size_rejects_bool_and_nonpositive() -> None:
    with pytest.raises(cv.Invalid):
        _validate_size(True)
    with pytest.raises(cv.Invalid):
        _validate_size(0)
    with pytest.raises(cv.Invalid):
        _validate_size(-5)
    assert _validate_size(0, allow_zero=True) == 0


@pytest.mark.parametrize("value", ["a/b.tsdb", "a\\b.tsdb"])
def test_validate_file_name_rejects_paths(value: str) -> None:
    with pytest.raises(cv.Invalid):
        _validate_file_name(value)


def test_validate_file_name_limits_utf8_bytes() -> None:
    assert _validate_file_name("é" * 32)
    with pytest.raises(cv.Invalid, match="longer than 64 bytes"):
        _validate_file_name("é" * 33)


def test_validate_file_name_accepts_plain() -> None:
    assert _validate_file_name("history.tsdb") == "history.tsdb"


@pytest.mark.parametrize("name", ["a,b", 'a"b', "a\nb", "a\rb"])
def test_validate_column_name_rejects_csv_specials(name: str) -> None:
    with pytest.raises(cv.Invalid, match="comma, a double quote or a line break"):
        _validate_column_name(name)


def test_validate_column_name_accepts_plain() -> None:
    assert _validate_column_name("temperature") == "temperature"


def test_validate_min_free_bytes_allows_zero() -> None:
    assert _validate_min_free_bytes(0) == 0
    assert _validate_min_free_bytes("32KB") == 32 * 1024


@pytest.mark.parametrize("value", ["1KB", "2KB", "3KB", 3072, 3424])
def test_validate_buffer_pool_size_keeps_the_query_block(value: object) -> None:
    # The engine needs a full in-memory block for its read block, write cache and query block.
    with pytest.raises(cv.Invalid, match="larger than 3424 bytes"):
        _validate_buffer_pool_size(value)


def test_validate_buffer_pool_size_accepts_a_usable_pool() -> None:
    assert _validate_buffer_pool_size(3425) == 3425
    assert _validate_buffer_pool_size("4KB") == 4096
    assert _validate_buffer_pool_size("32KB") == 32 * 1024


@pytest.mark.parametrize("page_size", [1024, 1500, 2048, 3000, 3072])
def test_validate_config_rejects_a_page_that_splits_a_pool_block(
    page_size: object,
) -> None:
    config = _config(paged_allocation=True, page_size=page_size)
    with pytest.raises(cv.Invalid, match="splits an engine block across pages"):
        _validate_config(config)


@pytest.mark.parametrize("page_size", [4096, 6144, 8192])
def test_validate_config_accepts_a_contiguous_page(page_size: int) -> None:
    config = _config(paged_allocation=True, page_size=page_size)
    assert _validate_config(config) is config


def test_validate_config_ignores_the_page_size_without_paged_allocation() -> None:
    config = _config(paged_allocation=False, page_size=1500)
    assert _validate_config(config) is config


def _column(name: str = "value", **kwargs: object) -> dict:
    column: dict = {
        CONF_NAME: name,
        CONF_SCALE_FACTOR: 1.0,
        CONF_OFFSET: 0.0,
        CONF_SENSOR: "source",
    }
    column.update(kwargs)
    return column


def _config(**kwargs: object) -> dict:
    config: dict = {
        CONF_COLUMNS: [_column()],
        CONF_MIN_FREE_BYTES: 32 * 1024,
        CONF_MAX_FILE_SIZE: 224 * 1024,
    }
    config.update(kwargs)
    return config


@pytest.mark.parametrize(
    "validator", [_validate_aggregate_window, _validate_aggregate_interval]
)
def test_aggregate_times_allow_zero_and_reject_overflow(
    validator: Callable[[object], object],
) -> None:
    validator("0s")
    with pytest.raises(cv.Invalid):
        validator("100000000min")


def test_validate_config_accepts_a_fitting_budget() -> None:
    config = _config()
    assert _validate_config(config) is config


def test_validate_config_rejects_duplicate_column_names() -> None:
    config = _config(columns=[_column("value"), _column("value")])
    with pytest.raises(cv.Invalid, match="duplicate column name"):
        _validate_config(config)


def test_validate_config_rejects_a_file_budget_without_a_record() -> None:
    assert _validate_config(_config(**{CONF_MAX_FILE_SIZE: 4096}))
    with pytest.raises(cv.Invalid, match="at least 4KB"):
        _validate_config(_config(**{CONF_MAX_FILE_SIZE: 4095}))


def test_validate_config_rejects_zero_scale_factor() -> None:
    config = _config(columns=[_column(scale_factor=0.0)])
    with pytest.raises(cv.Invalid, match="scale_factor must not be 0"):
        _validate_config(config)


def _final_validate_with_hub(
    hub: dict, platform: dict, source: dict | None = None, nested: bool = False
) -> None:
    """Run the sensor final validation with the column's source sensor declared."""
    entry = {CONF_ID: core.ID("source"), **(source or {})}
    full = Config()
    full[DOMAIN] = hub
    if nested:
        full["sensor"] = [{"humidity": entry}]
        path = ["sensor", 0, "humidity", CONF_ID]
    else:
        full["sensor"] = [entry]
        path = ["sensor", 0, CONF_ID]
    full.declare_ids.append((entry[CONF_ID], path))
    token = fv.full_config.set(full)
    try:
        _sensor_final_validate(platform)
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize("key", [CONF_AVERAGE, CONF_MIN])
def test_sensor_platform_requires_a_clock_for_aggregates(key: str) -> None:
    platform = {CONF_COLUMNS: [{CONF_COLUMN: "value", key: {}}]}
    with pytest.raises(cv.Invalid, match="need a time source"):
        _final_validate_with_hub(_config(), platform)
    # With a clock the same columns are accepted.
    _final_validate_with_hub(_config(**{CONF_TIME_ID: "clock"}), platform)


def test_sensor_platform_rejects_an_unknown_column() -> None:
    platform = {CONF_COLUMNS: [{CONF_COLUMN: "missing", CONF_AVERAGE: {}}]}
    with pytest.raises(cv.Invalid, match="'missing' is not a tsdb column"):
        _final_validate_with_hub(_config(**{CONF_TIME_ID: "clock"}), platform)


@pytest.mark.parametrize("nested", [False, True])
def test_aggregate_takes_the_source_unit_and_device_class(nested: bool) -> None:
    platform = {CONF_COLUMNS: [{CONF_COLUMN: "value", CONF_AVERAGE: {}, CONF_MIN: {}}]}
    source = {
        CONF_UNIT_OF_MEASUREMENT: "ppm",
        CONF_DEVICE_CLASS: "carbon_dioxide",
        CONF_ACCURACY_DECIMALS: 1,
    }
    _final_validate_with_hub(
        _config(**{CONF_TIME_ID: "clock"}), platform, source, nested
    )
    for key in (CONF_AVERAGE, CONF_MIN):
        aggregate = platform[CONF_COLUMNS][0][key]
        assert aggregate[CONF_UNIT_OF_MEASUREMENT] == "ppm"
        assert aggregate[CONF_DEVICE_CLASS] == "carbon_dioxide"
        assert aggregate[CONF_ACCURACY_DECIMALS] == 1


def test_aggregate_keeps_its_own_metadata() -> None:
    platform = {
        CONF_COLUMNS: [
            {
                CONF_COLUMN: "value",
                CONF_AVERAGE: {CONF_UNIT_OF_MEASUREMENT: "ppb"},
            }
        ]
    }
    source = {
        CONF_UNIT_OF_MEASUREMENT: "ppm",
        CONF_DEVICE_CLASS: "carbon_dioxide",
    }
    _final_validate_with_hub(_config(**{CONF_TIME_ID: "clock"}), platform, source)
    aggregate = platform[CONF_COLUMNS][0][CONF_AVERAGE]
    assert aggregate[CONF_UNIT_OF_MEASUREMENT] == "ppb"
    assert aggregate[CONF_DEVICE_CLASS] == "carbon_dioxide"


def test_aggregate_can_clear_the_source_metadata() -> None:
    empty = {CONF_UNIT_OF_MEASUREMENT: "", CONF_DEVICE_CLASS: ""}
    platform = {CONF_COLUMNS: [{CONF_COLUMN: "value", CONF_AVERAGE: dict(empty)}]}
    source = {
        CONF_UNIT_OF_MEASUREMENT: "ppm",
        CONF_DEVICE_CLASS: "carbon_dioxide",
    }
    _final_validate_with_hub(_config(**{CONF_TIME_ID: "clock"}), platform, source)
    assert platform[CONF_COLUMNS][0][CONF_AVERAGE] == empty


def test_aggregate_of_a_source_without_metadata_gets_none() -> None:
    platform = {CONF_COLUMNS: [{CONF_COLUMN: "value", CONF_AVERAGE: {}}]}
    _final_validate_with_hub(_config(**{CONF_TIME_ID: "clock"}), platform)
    assert platform[CONF_COLUMNS][0][CONF_AVERAGE] == {}


@pytest.mark.parametrize(
    "entry",
    [{"records": {}}, {CONF_COLUMNS: [{CONF_COLUMN: "value", CONF_AVERAGE: {}}]}],
)
def test_sensor_platform_rejects_a_second_sensor_for_one_value(entry: dict) -> None:
    platform = {"platform": DOMAIN, **entry}
    token = fv.full_config.set({"sensor": [platform, dict(platform)]})
    try:
        with pytest.raises(cv.Invalid, match="configured more than once"):
            _sensor_final_validate(platform)
    finally:
        fv.full_config.reset(token)


def test_text_sensor_platform_rejects_a_second_log() -> None:
    platform = {"platform": DOMAIN, "log": {}}
    token = fv.full_config.set({"text_sensor": [platform, dict(platform)]})
    try:
        with pytest.raises(cv.Invalid, match="configured more than once"):
            _text_sensor_final_validate(platform)
    finally:
        fv.full_config.reset(token)


def test_web_export_needs_the_web_server() -> None:
    CORE.loaded_integrations.discard("web_server")
    with pytest.raises(cv.Invalid, match="requires component web_server"):
        WEB_EXPORT_SCHEMA({})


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


def test_validate_config_accepts_finite_boundaries() -> None:
    config = _config(columns=[_column(scale_factor=1e300, offset=-1e300)])
    assert _validate_config(config) is config


def test_validate_config_limits_column_names_by_utf8_bytes() -> None:
    assert _validate_config(_config(columns=[_column("é" * 15 + "A")]))
    with pytest.raises(cv.Invalid, match="longer than 31 bytes"):
        _validate_config(_config(columns=[_column("é" * 16)]))


@pytest.mark.parametrize("value", ["internal", "auto", "AUTO"])
def test_validate_memory_accepts_modes(value: str) -> None:
    assert _validate_memory(value) == value.lower()


def test_validate_memory_rejects_unknown_mode() -> None:
    with pytest.raises(cv.Invalid):
        _validate_memory("sdram")


def test_validate_memory_requires_the_psram_component() -> None:
    with pytest.raises(cv.Invalid, match="requires component psram"):
        _validate_memory("psram")


def test_idf_manifest_declares_the_engine_versions() -> None:
    """The clang-tidy project reads the manifest, so the pins must not drift."""
    manifest = Path(esphome.components.__file__).parent.parent / "idf_component.yml"
    deps = yaml.safe_load(manifest.read_text(encoding="utf-8"))["dependencies"]

    for name, version in IDF_COMPONENTS.items():
        assert deps[name]["version"] == version


@pytest.fixture(autouse=True)
def vfs_checks(monkeypatch: pytest.MonkeyPatch) -> list[str]:
    """Record the filesystems asked for a vfs_path; the check itself is filesystem's."""
    checked: list[str] = []
    monkeypatch.setattr(tsdb, "require_vfs_path", checked.append)
    return checked


def _final(**config: object) -> None:
    _final_validate({CONF_FILESYSTEM_ID: "fs", **config})


def test_final_validate_requires_a_vfs_path(vfs_checks: list[str]) -> None:
    _with_full_config({}, lambda: _final(require_time=False))
    assert vfs_checks == ["fs"]


def _with_full_config(full_config: dict, func: Callable[[], None]) -> None:
    token = fv.full_config.set(full_config)
    try:
        func()
    finally:
        fv.full_config.reset(token)


def test_final_validate_accepts_a_time_component() -> None:
    _with_full_config(
        {CONF_TIME: [{"platform": "sntp"}]},
        lambda: _final(require_time=True),
    )


def test_final_validate_accepts_an_explicit_time_id() -> None:
    _with_full_config({}, lambda: _final(require_time=True, time_id="clock"))


def test_final_validate_accepts_require_time_off() -> None:
    _with_full_config({}, lambda: _final(require_time=False))


def test_final_validate_rejects_require_time_without_a_time_source() -> None:
    # Without a time component the clock never reaches an epoch, so every
    # interval would be dropped for as long as the device runs.
    def check() -> None:
        with pytest.raises(cv.Invalid, match="require_time needs a time source"):
            _final(require_time=True)

    _with_full_config({}, check)
