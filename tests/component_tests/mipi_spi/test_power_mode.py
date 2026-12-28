"""Validate power-mode actions and conditions against the display controller."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32
from esphome.components.mipi_spi.display import (
    CONFIG_SCHEMA,
    MODELS,
    _final_validate,
    _power_mode_wake_delay,
    _register_power_mode_target,
)
from esphome.config import load_config
from esphome.const import CONF_ID, CONF_MODEL, PlatformFramework
from esphome.core import CORE, ID
from tests.component_tests.types import SetCoreConfigCallable


def _custom_display(target: ID) -> dict:
    """A minimal CUSTOM-model display, which has no panel power modes."""
    return {
        CONF_ID: target,
        CONF_MODEL: "CUSTOM",
        "dc_pin": 18,
        "dimensions": {"width": 320, "height": 240},
        "init_sequence": [[0xA0, 0x01]],
    }


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


def test_power_modes_validate_the_target_model():
    """Keep unsupported displays valid unless a power action targets them."""
    target = ID("target")
    _register_power_mode_target({CONF_ID: target})

    with pytest.raises(
        cv.Invalid, match="Panel power modes are not supported by CUSTOM"
    ):
        _final_validate({CONF_ID: target, CONF_MODEL: "CUSTOM"})


def test_untargeted_unsupported_display_stays_valid(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A panel that cannot do power modes is fine as long as nothing asks it to."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32},
    )

    # Runs to the end of final validation instead of tripping the power-mode check.
    _final_validate(CONFIG_SCHEMA(_custom_display(ID("target"))))


@pytest.mark.parametrize("model", ["ES3C35P", "ES3C35P-NS"])
def test_st77922_presets_share_wake_timing(model):
    """Both board presets inherit the ST77922 capability."""
    assert _power_mode_wake_delay(MODELS[model]) == 120


@pytest.mark.parametrize(
    "enumerated",
    ["POWER_MODE_SLEEP", "POWER_MODE_DISPLAY_OFF", "POWER_MODE_ON"],
    ids=["sleep", "display_off", "on"],
)
def test_condition_alone_opts_into_the_power_mode_cpp(
    enumerated: str,
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """A config that only reads the mode still compiles the power-mode C++.

    Every mode is exercised, in both wait_until forms: the condition: mapping
    and the bare one.
    """
    main_cpp = generate_main(component_fixture_path("power_mode_condition.yaml"))

    assert "USE_MIPI_SPI_POWER_MODE" in _defines()
    assert (
        f"return ::panel->is_power_mode(mipi_spi::PowerMode::{enumerated});" in main_cpp
    )


def test_action_alone_opts_into_the_power_mode_cpp(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """Setting the mode still opts in on its own, as it did before the condition."""
    main_cpp = generate_main(component_fixture_path("power_mode_action.yaml"))

    assert "USE_MIPI_SPI_POWER_MODE" in _defines()
    assert (
        "::panel->set_power_mode(mipi_spi::PowerMode::POWER_MODE_SLEEP);" in main_cpp
    )


def test_untargeted_panel_gets_no_power_mode_cpp(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """jc3636w518 has no power modes; an untouched config must not ask for them."""
    generate_main(component_fixture_path("native.yaml"))

    assert "USE_MIPI_SPI_POWER_MODE" not in _defines()


def test_condition_on_unsupported_panel_is_rejected(tmp_path: Path) -> None:
    """Reading the mode registers the target, so the panel support check applies."""
    yaml_file = tmp_path / "unsupported_condition.yaml"
    yaml_file.write_text(
        """
esphome:
  name: unsupported-condition

esp32:
  board: esp32dev

spi:
  clk_pin: GPIO18
  mosi_pin: GPIO23

display:
  - platform: mipi_spi
    id: panel
    model: custom
    dc_pin: GPIO19
    dimensions:
      width: 320
      height: 240
    init_sequence:
      - [0xA0, 0x01]

script:
  - id: check
    then:
      - wait_until:
          mipi_spi.is_power_mode:
            id: panel
            mode: sleep
"""
    )
    CORE.config_path = yaml_file

    errors = load_config({}).errors

    assert len(errors) == 1
    assert "Panel power modes are not supported by CUSTOM" in str(errors[0])
    assert errors[0].path[-1] == CONF_MODEL