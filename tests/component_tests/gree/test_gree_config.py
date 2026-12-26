"""Tests for gree climate direction-default configuration."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    "model",
    [
        "generic",
        "yan",
        "yaa",
        "yac",
        "yac1fb9",
        "yb1fa",
        "yx1ff",
        "yag",
        "yaw1f",
        "yaa1fb8",
    ],
)
def test_schema_accepts_all_builtin_models(
    model: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """All built-in Gree climate models accept default auto direction settings."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": f"Gree {model.upper()}",
            "model": model,
            "receiver_id": "rcvr",
        }
    )

    assert str(validated["model"]) == model
    assert str(validated["horizontal_default"]) == "auto"
    assert str(validated["vertical_default"]) == "auto"
    assert "receiver_id" in validated


@pytest.mark.parametrize(
    "model",
    ["yan", "yaa", "yac", "yac1fb9", "yag", "yaw1f", "yaa1fb8"],
)
def test_schema_accepts_vertical_default_on_supported_models(
    model: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Models that serialize vertical vane positions accept vertical_default."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": f"Gree {model.upper()}",
            "model": model,
            "vertical_default": "up",
        }
    )
    assert str(validated["vertical_default"]) == "up"


@pytest.mark.parametrize("model", ["yac", "yag", "yaw1f"])
def test_schema_accepts_horizontal_default_on_supported_models(
    model: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Models that serialize horizontal vane positions accept horizontal_default."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": f"Gree {model.upper()}",
            "model": model,
            "horizontal_default": "middle",
        }
    )
    assert str(validated["horizontal_default"]) == "middle"


@pytest.mark.parametrize(
    ("model", "option", "value", "message"),
    [
        ("generic", "vertical_default", "up", "'vertical_default' is not supported"),
        ("yb1fa", "vertical_default", "up", "'vertical_default' is not supported"),
        ("yx1ff", "vertical_default", "up", "'vertical_default' is not supported"),
        (
            "generic",
            "horizontal_default",
            "left",
            "'horizontal_default' is not supported",
        ),
        ("yan", "horizontal_default", "left", "'horizontal_default' is not supported"),
        ("yaa", "horizontal_default", "left", "'horizontal_default' is not supported"),
        (
            "yaa1fb8",
            "horizontal_default",
            "left",
            "'horizontal_default' is not supported",
        ),
    ],
)
def test_schema_rejects_unsupported_model_direction_defaults(
    model: str,
    option: str,
    value: str,
    message: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Non-auto vane defaults are rejected on models that do not transmit them."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA(
            {
                "name": f"Gree {model.upper()} Unsupported",
                "model": model,
                option: value,
            }
        )


def test_direction_defaults_to_auto(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Omitting direction defaults leaves the vanes at auto."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": "Gree YAC",
            "model": "yac",
        }
    )

    assert str(validated["horizontal_default"]) == "auto"
    assert str(validated["vertical_default"]) == "auto"


def test_schema_rejects_invalid_direction_values(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Direction defaults are constrained to known enum values."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="Unknown value 'invalid'"):
        CONFIG_SCHEMA(
            {
                "name": "Gree YAC Invalid",
                "model": "yac",
                "vertical_default": "invalid",
            }
        )


def test_codegen_skips_auto_defaults(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Default auto values omit setter calls."""
    default_cpp = generate_main(component_config_path("yan.yaml"))
    assert "set_horizontal_default" not in default_cpp
    assert "set_vertical_default" not in default_cpp


def test_codegen_emits_non_auto_defaults(
    generate_main: Callable[[Path], str],
    tmp_path: Path,
) -> None:
    """Explicit non-auto values emit setter calls."""
    custom_yaml = tmp_path / "yac_directions.yaml"
    custom_yaml.write_text(
        """esphome:
  name: gree-dir-test

esp32:
  board: esp32dev

remote_transmitter:
  id: xmitr
  pin: GPIO4
  carrier_duty_percent: 50%

climate:
  - platform: gree
    name: GREE YAC
    model: yac
    transmitter_id: xmitr
    horizontal_default: middle
    vertical_default: up
""",
        encoding="utf-8",
    )
    custom_cpp = generate_main(custom_yaml)
    assert "set_horizontal_default(gree::HORIZONTAL_DIRECTION_MIDDLE)" in custom_cpp
    assert "set_vertical_default(gree::VERTICAL_DIRECTION_UP)" in custom_cpp
