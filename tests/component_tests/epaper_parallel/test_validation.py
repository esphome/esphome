"""Tests for epaper_parallel model defaults and size checks."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.display import get_display_metadata
from esphome.components.epaper_parallel.display import (
    CONF_CKV_HIGH_CLOCKS,
    CONF_CLEAR_FRAMES,
    MODELS,
    _add_metadata,
    _check_sizes,
    _model_schema,
)
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32S3
from esphome.const import (
    CONF_DATA_PINS,
    CONF_HEIGHT,
    CONF_ID,
    CONF_UPDATE_INTERVAL,
    CONF_WIDTH,
    PlatformFramework,
)
from tests.component_tests.types import SetCoreConfigCallable

T5 = MODELS["lilygo-t5-s3-pro"]


@pytest.fixture
def esp32s3(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )


@pytest.mark.usefixtures("esp32s3")
def test_model_supplies_size_pins_and_interval() -> None:
    config = _model_schema(T5)({})
    assert config[CONF_WIDTH] == 960
    assert config[CONF_HEIGHT] == 540
    assert config[CONF_DATA_PINS] == [5, 6, 7, 15, 16, 17, 18, 8]
    assert config[CONF_UPDATE_INTERVAL].total_seconds == 60


@pytest.mark.usefixtures("esp32s3")
def test_metadata_offers_hardware_rotation() -> None:
    config = _add_metadata(_model_schema(T5)({}))
    meta = get_display_metadata(config[CONF_ID])
    assert meta.has_hardware_rotation
    assert (meta.width, meta.height) == (960, 540)
    assert not meta.has_writer


@pytest.mark.usefixtures("esp32s3")
@pytest.mark.parametrize(
    "overrides",
    [
        {CONF_WIDTH: 16},
        {CONF_HEIGHT: 1005},
        {CONF_CLEAR_FRAMES: 0},
        {CONF_CKV_HIGH_CLOCKS: 62},
    ],
)
def test_schema_rejects(overrides: dict[str, Any]) -> None:
    with pytest.raises(cv.Invalid):
        _model_schema(T5)(overrides)


@pytest.mark.parametrize(
    ("width", "ckv"),
    [(960, 60), (960, 236), (976, 240), (32, 4)],
)
def test_sizes_accepted(width: int, ckv: int) -> None:
    _check_sizes({CONF_WIDTH: width, CONF_CKV_HIGH_CLOCKS: ckv})


@pytest.mark.parametrize(
    ("width", "ckv", "message"),
    [
        (968, 60, "multiple of 16"),
        (960, 240, "at most 236"),
        (32, 5, "at most 4"),
    ],
)
def test_sizes_rejected(width: int, ckv: int, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _check_sizes({CONF_WIDTH: width, CONF_CKV_HIGH_CLOCKS: ckv})
