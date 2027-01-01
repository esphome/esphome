"""Tests for epaper_parallel model defaults, model checks and size checks."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.display import get_display_metadata
from esphome.components.epaper_parallel.display import (
    CONF_CKV_HIGH_CLOCKS,
    CONF_CLEAR_FRAMES,
    MODELS,
    _add_metadata,
    _check_model,
    _check_sizes,
    _model_schema,
)
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32S3
from esphome.const import (
    CONF_DATA_PINS,
    CONF_HEIGHT,
    CONF_ID,
    CONF_MODEL,
    CONF_UPDATE_INTERVAL,
    CONF_WIDTH,
    PlatformFramework,
)
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

PRO = MODELS["lilygo-t5-s3-pro"]
T5 = MODELS["lilygo-t5-epaper-s3"]


@pytest.fixture
def esp32s3(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )


@pytest.mark.usefixtures("esp32s3")
def test_model_supplies_size_pins_and_interval() -> None:
    config = _model_schema(PRO)({})
    assert config[CONF_WIDTH] == 960
    assert config[CONF_HEIGHT] == 540
    assert config[CONF_DATA_PINS] == [5, 6, 7, 15, 16, 17, 18, 8]
    assert config[CONF_UPDATE_INTERVAL].total_seconds == 60


@pytest.mark.usefixtures("esp32s3")
def test_metadata_offers_hardware_rotation() -> None:
    config = _add_metadata(_model_schema(PRO)({}))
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
        _model_schema(PRO)(overrides)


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


@pytest.mark.usefixtures("esp32s3")
def test_register_model_supplies_its_pins() -> None:
    config = _model_schema(T5)({})
    assert config[CONF_DATA_PINS] == [8, 1, 2, 3, 4, 5, 6, 7]
    assert (config["pclk_pin"], config["sph_pin"], config["ckv_pin"]) == (41, 40, 38)
    assert (
        config["config_data_pin"],
        config["config_clock_pin"],
        config["config_strobe_pin"],
    ) == (13, 12, 0)


@pytest.mark.usefixtures("esp32s3")
@pytest.mark.parametrize("key", ["oe_pin", "mode_pin", "le_pin", "stv_pin"])
def test_register_model_has_no_tps65185_pins(key: str) -> None:
    with pytest.raises(cv.Invalid):
        _model_schema(T5)({key: 9})


def test_tps65185_model_needs_the_component(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(CORE, "loaded_integrations", {"esp32"})
    config = {CONF_MODEL: "lilygo-t5-s3-pro", CONF_WIDTH: 960, CONF_CKV_HIGH_CLOCKS: 60}
    with pytest.raises(cv.Invalid, match="add the tps65185 component"):
        _check_model(config)
    monkeypatch.setattr(CORE, "loaded_integrations", {"esp32", "tps65185"})
    _check_model(config)


@pytest.mark.parametrize(
    ("width", "ckv"),
    [(960, 60), (144, 4), (160, 16)],
)
def test_register_model_widths_accepted(width: int, ckv: int) -> None:
    _check_model(
        {
            CONF_MODEL: "lilygo-t5-epaper-s3",
            CONF_WIDTH: width,
            CONF_CKV_HIGH_CLOCKS: ckv,
        }
    )


@pytest.mark.parametrize(
    ("width", "ckv"),
    [(128, 4), (160, 64), (32, 4)],
)
def test_register_model_widths_rejected(width: int, ckv: int) -> None:
    with pytest.raises(cv.Invalid, match="room for the STV write"):
        _check_model(
            {
                CONF_MODEL: "lilygo-t5-epaper-s3",
                CONF_WIDTH: width,
                CONF_CKV_HIGH_CLOCKS: ckv,
            }
        )
