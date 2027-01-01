"""Config-validation tests for the scd4x sensor component."""

from collections.abc import Callable
from pathlib import Path

import pytest
from voluptuous import Invalid

from esphome.components.scd4x.sensor import (
    CONF_AUTOMATIC_SELF_CALIBRATION_TARGET,
    CONFIG_SCHEMA,
)
from esphome.const import CONF_AUTOMATIC_SELF_CALIBRATION, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.fixture(autouse=True)
def _core(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)


def test_asc_target_with_asc() -> None:
    """The target is accepted while automatic self calibration runs (its default)."""
    config = CONFIG_SCHEMA({CONF_AUTOMATIC_SELF_CALIBRATION_TARGET: 425})
    assert config[CONF_AUTOMATIC_SELF_CALIBRATION_TARGET] == 425


def test_asc_target_without_asc() -> None:
    """The target does nothing with automatic self calibration off, so it is rejected."""
    with pytest.raises(Invalid, match="requires automatic_self_calibration: true"):
        CONFIG_SCHEMA(
            {
                CONF_AUTOMATIC_SELF_CALIBRATION: False,
                CONF_AUTOMATIC_SELF_CALIBRATION_TARGET: 425,
            }
        )


@pytest.mark.parametrize("target", [399, 1001])
def test_asc_target_range(target: int) -> None:
    """The sensor takes targets from 400 to 1000 ppm."""
    with pytest.raises(Invalid):
        CONFIG_SCHEMA({CONF_AUTOMATIC_SELF_CALIBRATION_TARGET: target})


@pytest.mark.parametrize(
    ("diagnostics", "enabled"),
    [
        ("", False),
        ("    ready_diagnostics: false\n", False),
        ("    ready_diagnostics: true\n", True),
        (
            "    ready_diagnostics: false\n  - platform: scd4x\n    ready_diagnostics: true\n",
            True,
        ),
    ],
    ids=["default", "disabled", "enabled", "mixed"],
)
def test_diagnostics_code_is_compiled_only_when_enabled(
    generate_defines: Callable[[str], set[str]], diagnostics: str, enabled: bool
) -> None:
    body = (
        "i2c:\n  sda: GPIO4\n  scl: GPIO5\nsensor:\n  - platform: scd4x\n" + diagnostics
    )
    assert ("USE_SCD4X_READY_DIAGNOSTICS" in generate_defines(body)) is enabled


def test_diagnostics_are_enabled_only_for_the_configured_instance(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    config = tmp_path / "test.yaml"
    config.write_text(
        """esphome:
  name: test
esp8266:
  board: d1_mini
logger:
i2c:
  sda: GPIO4
  scl: GPIO5
sensor:
  - platform: scd4x
    id: enabled
    ready_diagnostics: true
  - platform: scd4x
    id: disabled
"""
    )
    main_cpp = generate_main(config)
    assert "enabled->set_ready_diagnostics(true);" in main_cpp
    assert "disabled->set_ready_diagnostics(" not in main_cpp
