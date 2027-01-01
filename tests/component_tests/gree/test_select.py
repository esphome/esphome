"""Tests for the GREE select platform."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.gree.select import (
    CONF_GREE_ID,
    CONF_HORIZONTAL_SWING,
    CONF_VERTICAL_SWING,
    CONFIG_SCHEMA,
    _validate_model,
)
from esphome.const import CONF_ID, CONF_MODEL
from esphome.core import CORE, ID
import esphome.final_validate as fv
from esphome.types import ConfigType


def _validate_with_model(model: str, config: ConfigType) -> None:
    climate_id = ID("gree_climate", is_declaration=True)
    full_config = fv.full_config.get()
    full_config["climate"] = [{CONF_ID: climate_id, CONF_MODEL: model}]
    full_config.declare_ids.append((climate_id, ["climate", 0, CONF_ID]))
    _validate_model({CONF_GREE_ID: ID("gree_climate", is_declaration=False), **config})


@pytest.mark.parametrize(
    ("model", "config", "message"),
    [
        (
            "generic",
            {CONF_VERTICAL_SWING: {}},
            "does not support vertical_swing select",
        ),
        (
            "yan",
            {CONF_HORIZONTAL_SWING: {}},
            "does not support horizontal_swing select",
        ),
        (
            "yaa1fb8",
            {CONF_HORIZONTAL_SWING: {}},
            "does not support horizontal_swing select",
        ),
    ],
)
def test_unsupported_select_is_rejected(
    model: str, config: ConfigType, message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate_with_model(model, config)


@pytest.mark.parametrize(
    ("model", "config"),
    [
        ("yan", {CONF_VERTICAL_SWING: {}}),
        ("yaa1fb8", {CONF_VERTICAL_SWING: {}}),
        ("yag1fb3", {CONF_VERTICAL_SWING: {}, CONF_HORIZONTAL_SWING: {}}),
        ("yac", {CONF_VERTICAL_SWING: {}, CONF_HORIZONTAL_SWING: {}}),
    ],
)
def test_supported_select_is_accepted(model: str, config: ConfigType) -> None:
    _validate_with_model(model, config)


def test_select_emits_define(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("yag1fb3_select.yaml"))
    assert "USE_GREE_SELECT" in {define.name for define in CORE.defines}
    assert "set_horizontal_swing_select(" in main_cpp
    assert "set_vertical_swing_select(" in main_cpp
    for option in (
        '"Swing Up"',
        '"Swing Middle"',
        '"Swing Down"',
        '"Left and Right"',
        '"Swing Outward"',
    ):
        assert option in main_cpp


def test_config_without_select_omits_define(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("yan.yaml"))
    assert "USE_GREE_SELECT" not in {define.name for define in CORE.defines}


def test_empty_select_block_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="Must contain at least one"):
        CONFIG_SCHEMA({CONF_GREE_ID: "gree_climate"})
