"""Configuration and code generation for the Daikin Madoka climate platform."""

import pytest

from esphome import config_validation as cv
from esphome.__main__ import generate_cpp_contents
from esphome.components.daikin_madoka.climate import (
    CONFIG_SCHEMA,
    FINAL_VALIDATE_SCHEMA,
)
from esphome.config import validate_config
from esphome.const import PlatformFramework
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

BASE = {"name": "Madoka", "ble_client_id": "controller"}


def _entities(*keys: str) -> ConfigType:
    return {key: {"name": key.replace("_", " ")} for key in keys}


@pytest.mark.parametrize(
    ("options", "adaptive", "extended"),
    [
        ({"update_interval": "never"}, False, False),
        ({"adaptive_setpoints": True, "update_interval": "44999ms"}, True, False),
        ({"readings": _entities("power")}, False, True),
        ({"readings": _entities("temperature_profile")}, True, True),
        ({"controls": _entities("heat_target")}, True, True),
        ({"controls": _entities("cool_target")}, True, True),
    ],
)
def test_optional_features(options: ConfigType, adaptive: bool, extended: bool) -> None:
    """Sharing the parser with extra readings must not change legacy climate behavior."""
    cfg = validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble_tracker": {},
            "esp32_ble": {"io_capability": "display_yes_no"},
            "ble_client": [{"id": "controller", "mac_address": "00:00:00:00:00:01"}],
            "climate": [{"platform": "daikin_madoka", **BASE, **options}],
        },
        {},
    )
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    defines = {define.name for define in CORE.defines}
    assert ("USE_DAIKIN_MADOKA_EXTENDED" in defines) == extended
    assert ("USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS" in defines) == (adaptive or extended)
    assert ("->enable_adaptive_setpoints();" in CORE.cpp_main_section) == adaptive
    assert ("->enable_readings();" in CORE.cpp_main_section) == ("readings" in options)


@pytest.mark.parametrize(
    ("control", "reading"),
    [
        ("screen_contrast", "display_contrast"),
        ("screen_brightness", "display_brightness"),
        ("led_ring", "ring_brightness"),
        ("cooling_speed", "cooling_fan"),
        ("heating_speed", "heating_fan"),
        ("reset_filter", "filter_cleaning"),
    ],
)
@pytest.mark.parametrize("with_readback", [False, True])
def test_control_requires_readback(
    control: str, reading: str, with_readback: bool
) -> None:
    options = {**BASE, "controls": _entities(control)}
    if with_readback:
        readback = {reading: {"name": "Readback", "internal": True}}
        CONFIG_SCHEMA({**options, "readings": readback})
    else:
        with pytest.raises(cv.Invalid, match=reading):
            CONFIG_SCHEMA(options)


@pytest.mark.parametrize("layout", ["linked", "independent"])
def test_layout_enables_adaptive_setpoints(layout: str) -> None:
    controls = _entities("auto_target", "heat_target", "cool_target")
    config = CONFIG_SCHEMA({**BASE, "initial_layout": layout, "controls": controls})
    assert config["adaptive_setpoints"]


@pytest.mark.parametrize("missing", ["auto_target", "heat_target", "cool_target"])
def test_layout_requires_all_targets(missing: str) -> None:
    controls = _entities("auto_target", "heat_target", "cool_target")
    del controls[missing]
    with pytest.raises(cv.Invalid, match=missing):
        CONFIG_SCHEMA({**BASE, "initial_layout": "linked", "controls": controls})


@pytest.mark.parametrize(
    "options",
    [
        {"adaptive_setpoints": True, "update_interval": "45s"},
        {"readings": _entities("temperature_profile"), "update_interval": "60s"},
        {"controls": _entities("heat_target"), "update_interval": "never"},
    ],
)
def test_profile_must_be_refreshed_before_expiry(options: ConfigType) -> None:
    with pytest.raises(cv.Invalid, match="update_interval"):
        CONFIG_SCHEMA({**BASE, **options})


def test_pairing_requires_numeric_comparison(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"esp32_ble": {"io_capability": "none"}},
    )
    with pytest.raises(cv.Invalid, match="numeric comparison"):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(BASE))
