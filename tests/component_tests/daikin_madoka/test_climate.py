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
from tests.component_tests.helpers import get_define_value
from tests.component_tests.types import SetCoreConfigCallable

BASE = {"name": "Madoka", "ble_client_id": "controller"}


@pytest.mark.parametrize(
    ("options", "adaptive"),
    [
        ({"update_interval": "never"}, False),
        ({"adaptive_setpoints": True, "update_interval": "30s"}, True),
    ],
)
def test_optional_features(options: ConfigType, adaptive: bool) -> None:
    """A legacy configuration must not enable the adaptive parser."""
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
    assert ("USE_DAIKIN_MADOKA_ADAPTIVE_SETPOINTS" in defines) == adaptive
    expected_expiry = "45000" if adaptive else None
    assert get_define_value("DAIKIN_MADOKA_SETPOINT_EXPIRY_MS") == expected_expiry
    assert ("->enable_adaptive_setpoints();" in CORE.cpp_main_section) == adaptive


@pytest.mark.parametrize("interval", ["30001ms", "44999ms", "45s", "60s", "never"])
def test_profile_must_be_refreshed_before_expiry(interval: str) -> None:
    with pytest.raises(cv.Invalid, match="update_interval of 30s or less"):
        CONFIG_SCHEMA({**BASE, "adaptive_setpoints": True, "update_interval": interval})


def test_pairing_requires_numeric_comparison(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={"esp32_ble": {"io_capability": "none"}},
    )
    with pytest.raises(cv.Invalid, match="numeric comparison"):
        FINAL_VALIDATE_SCHEMA(CONFIG_SCHEMA(BASE))
