"""Check the Madoka number platform and its climate dependency."""

import pytest

from esphome.__main__ import generate_cpp_contents
from esphome.config import Config, validate_config
from esphome.core import CORE
from esphome.types import ConfigType

CONTROLS = {
    "heat_target": {"name": "Heat"},
    "cool_target": {"name": "Cool"},
}
AUTO = {**CONTROLS, "auto_target": {"name": "Target"}}


def _validate(
    *numbers: ConfigType, adaptive: bool = True, interval: str = "10s"
) -> Config:
    return validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble_tracker": {},
            "esp32_ble": {"io_capability": "display_yes_no"},
            "ble_client": [{"id": "controller", "mac_address": "00:00:00:00:00:01"}],
            "climate": [
                {
                    "platform": "daikin_madoka",
                    "name": "Madoka",
                    "id": "my_climate",
                    "ble_client_id": "controller",
                    "adaptive_setpoints": adaptive,
                    "update_interval": interval,
                }
            ],
            "number": [{"platform": "daikin_madoka", **opts} for opts in numbers],
        },
        {},
    )


@pytest.mark.parametrize(
    "options",
    [
        CONTROLS,
        AUTO,
        {**AUTO, "initial_layout": "independent", "daikin_madoka_id": "my_climate"},
    ],
)
def test_target_controls(options: ConfigType) -> None:
    cfg = _validate(options, interval="30s")
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    defines = {define.name for define in CORE.defines}
    assert "USE_DAIKIN_MADOKA_TARGETS" in defines
    assert ("USE_DAIKIN_MADOKA_LAYOUT_PREFERENCES" in defines) == (
        "auto_target" in options
    )
    main = CORE.cpp_main_section
    assert "->set_heat_target_number(" in main
    assert "->set_cool_target_number(" in main
    assert ("->set_auto_target_number(" in main) == ("auto_target" in options)
    assert ("->set_initial_independent();" in main) == ("initial_layout" in options)


@pytest.mark.parametrize(
    ("options", "reason"),
    [
        ({"auto_target": {"name": "Target"}}, "heat_target"),
        ({**CONTROLS, "initial_layout": "linked"}, "auto_target"),
        ({**AUTO, "initial_layout": "unknown"}, "unknown"),
    ],
)
def test_layout_requires_all_controls(options: ConfigType, reason: str) -> None:
    assert reason in str(_validate(options).errors)


def test_targets_require_adaptive() -> None:
    assert "adaptive_setpoints" in str(_validate(CONTROLS, adaptive=False).errors)


def test_targets_require_fresh_profile() -> None:
    assert "30s or less" in str(_validate(AUTO, interval="31s").errors)


def test_one_layout_per_controller() -> None:
    assert "one number entry" in str(
        _validate(CONTROLS, {"heat_target": {"name": "Second heat"}}).errors
    )
