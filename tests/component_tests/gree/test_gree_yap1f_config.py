"""Tests for gree YAP1F climate configuration validation."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.gree.switch import _validate_features_for_model
from esphome.const import CONF_LIGHT, PlatformFramework
from esphome.core import CORE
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
        "yap1f",
    ],
)
def test_schema_accepts_all_builtin_models(
    model: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """All built-in Gree climate models are accepted."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    config: dict[str, str] = {
        "name": f"Gree {model.upper()}",
        "model": model,
    }
    if model != "yap1f":
        config["receiver_id"] = "rcvr"

    validated = CONFIG_SCHEMA(config)

    assert str(validated["model"]) == model
    if model != "yap1f":
        assert "receiver_id" in validated


def test_yap1f_model_emits_its_define(
    generate_main: Callable[[Path], str],
    tmp_path: Path,
) -> None:
    """Configuring yap1f emits USE_GREE_YAP1F and omits other model defines."""
    yap1f_yaml = tmp_path / "yap1f.yaml"
    yap1f_yaml.write_text(
        """esphome:
  name: gree-yap1f-test

esp32:
  board: esp32dev

remote_transmitter:
  id: xmitr
  pin: GPIO4
  carrier_duty_percent: 50%

climate:
  - platform: gree
    name: GREE YAP1F
    model: yap1f
    transmitter_id: xmitr
""",
        encoding="utf-8",
    )
    generate_main(yap1f_yaml)
    defines = {define.name for define in CORE.defines}
    assert "USE_GREE_YAP1F" in defines
    assert not ({"USE_GREE_YAW1F", "USE_GREE_YAA1FB8", "USE_GREE_IFEEL"} & defines)


def test_other_models_leave_yap1f_define_out(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Non-yap1f models do not define USE_GREE_YAP1F."""
    generate_main(component_config_path("yan.yaml"))
    assert "USE_GREE_YAP1F" not in {define.name for define in CORE.defines}


def test_yap1f_rejects_feature_switches() -> None:
    """YAP1F stays outside gree switch MODEL_FEATURES."""
    with pytest.raises(cv.Invalid, match="Gree switches are only supported for"):
        _validate_features_for_model("yap1f", {CONF_LIGHT: {}})


def test_yap1f_rejects_use_fahrenheit(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """YAP1F transmit path does not encode Fahrenheit mode."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=r"extra keys not allowed.*use_fahrenheit"):
        CONFIG_SCHEMA(
            {
                "name": "Gree YAP1F Fahrenheit",
                "model": "yap1f",
                "use_fahrenheit": True,
            }
        )


def test_yap1f_rejects_receiver_id(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """YAP1F is transmit-only and rejects receiver configuration."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=r"extra keys not allowed.*receiver_id"):
        CONFIG_SCHEMA(
            {
                "name": "Gree YAP1F Receiver",
                "model": "yap1f",
                "receiver_id": "rcvr",
            }
        )


@pytest.mark.parametrize("model", ["yap1f", "yan"])
def test_non_yaa1fb8_models_reject_ifeel_in_schema(
    model: str,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Only yaa1fb8 exposes ifeel in the typed schema."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.gree.climate import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=r"extra keys not allowed.*ifeel"):
        CONFIG_SCHEMA(
            {
                "name": f"Gree {model.upper()} iFeel",
                "model": model,
                "ifeel": True,
            }
        )
