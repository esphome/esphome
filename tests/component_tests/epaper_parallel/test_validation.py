"""Tests for epaper_parallel model defaults and bus size checks."""

from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.epaper_parallel.display import (
    CONF_CKV_HIGH_CLOCKS,
    _apply_model,
)
from esphome.const import CONF_HEIGHT, CONF_MODEL, CONF_WIDTH


def _config(**overrides: Any) -> dict[str, Any]:
    config: dict[str, Any] = {CONF_MODEL: "lilygo-t5-s3-pro", CONF_CKV_HIGH_CLOCKS: 60}
    config.update(overrides)
    return config


def test_model_sets_size_and_pins() -> None:
    config = _apply_model(_config())
    assert config[CONF_WIDTH] == 960
    assert config[CONF_HEIGHT] == 540
    assert config["data_pins"] == [5, 6, 7, 15, 16, 17, 18, 8]


@pytest.mark.parametrize(
    "overrides",
    [
        {CONF_WIDTH: 976},
        {CONF_CKV_HIGH_CLOCKS: 240},
        {CONF_WIDTH: 16, CONF_CKV_HIGH_CLOCKS: 4},
    ],
)
def test_accepted(overrides: dict[str, Any]) -> None:
    _apply_model(_config(**overrides))


@pytest.mark.parametrize(
    ("overrides", "message"),
    [
        ({CONF_WIDTH: 968}, "multiple of 16"),
        ({CONF_CKV_HIGH_CLOCKS: 244}, "at most 240"),
        ({CONF_WIDTH: 16, CONF_CKV_HIGH_CLOCKS: 8}, "at most 4"),
    ],
)
def test_rejected(overrides: dict[str, Any], message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _apply_model(_config(**overrides))
