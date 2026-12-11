"""Tests for heatpumpir climate light option validation and codegen."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.const import CONF_LIGHT, PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable


def _write_heatpumpir_yaml(
    tmp_path: Path, protocol: str, light: bool | None = None
) -> Path:
    light_line = ""
    if light is not None:
        light_line = f"\n    light: {'true' if light else 'false'}"
    cfg = tmp_path / "heatpumpir_light.yaml"
    cfg.write_text(
        f"""
esphome:
  name: heatpumpir-test

esp8266:
  board: d1_mini

remote_transmitter:
  pin: GPIO4
  carrier_duty_percent: 50%

climate:
  - platform: heatpumpir
    id: hp_climate
    name: HeatpumpIR Light Test
    protocol: {protocol}
    horizontal_default: auto
    vertical_default: up
    min_temperature: 16
    max_temperature: 30{light_line}
""",
        encoding="utf-8",
    )
    return cfg


@pytest.mark.parametrize(
    ("name", "protocol", "light"),
    [
        ("HeatpumpIR Gree YAP", "greeyap", False),
        ("HeatpumpIR Gree YAP", "greeyap", True),
        ("HeatpumpIR Vaillant", "vaillantvai8", False),
        ("HeatpumpIR Vaillant", "vaillantvai8", True),
    ],
)
def test_supported_protocols_allow_light_option(
    name: str,
    protocol: str,
    light: bool,
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Supported protocols allow configuring the light flag."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.heatpumpir.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": name,
            "protocol": protocol,
            "horizontal_default": "auto",
            "vertical_default": "up",
            "min_temperature": 16,
            "max_temperature": 30,
            "light": light,
        }
    )
    assert validated[CONF_LIGHT] is light


def test_non_light_protocol_without_light_option_validates(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Other protocols still validate fine as long as light is not provided."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.heatpumpir.climate import CONFIG_SCHEMA

    validated = CONFIG_SCHEMA(
        {
            "name": "HeatpumpIR Gree YAC",
            "protocol": "greeyac",
            "horizontal_default": "auto",
            "vertical_default": "up",
            "min_temperature": 16,
            "max_temperature": 30,
        }
    )
    assert CONF_LIGHT not in validated


def test_non_light_capable_protocol_rejects_light_option(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Only light-capable protocols accept the light flag in heatpumpir."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)

    from esphome.components.heatpumpir.climate import CONFIG_SCHEMA

    with pytest.raises(
        cv.Invalid,
        match=r"light is only configurable for protocols greeyap, vaillantvai8 in heatpumpir",
    ):
        CONFIG_SCHEMA(
            {
                "name": "HeatpumpIR Gree YAC Light",
                "protocol": "greeyac",
                "horizontal_default": "auto",
                "vertical_default": "up",
                "min_temperature": 16,
                "max_temperature": 30,
                "light": False,
            }
        )


@pytest.mark.parametrize(
    ("protocol", "light", "expected_define", "expected_setter"),
    [
        (
            "greeyap",
            False,
            "USE_HEATPUMPIR_GREEYAP_LIGHT",
            "hp_climate->set_light(false);",
        ),
        (
            "greeyap",
            True,
            "USE_HEATPUMPIR_GREEYAP_LIGHT",
            "hp_climate->set_light(true);",
        ),
        ("greeyap", None, None, None),
        (
            "vaillantvai8",
            False,
            "USE_HEATPUMPIR_VAILLANTVAI8_LIGHT",
            "hp_climate->set_light(false);",
        ),
        ("vaillantvai8", None, None, None),
        ("greeyac", None, None, None),
    ],
)
def test_heatpumpir_light_codegen(
    protocol: str,
    light: bool | None,
    expected_define: str | None,
    expected_setter: str | None,
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
) -> None:
    """Codegen emits USE_HEATPUMPIR_LIGHT, protocol define, and set_light only when light is configured."""
    main_cpp = generate_main(_write_heatpumpir_yaml(tmp_path, protocol, light))
    defines = {d.name for d in CORE.defines}

    if expected_define is not None:
        assert "USE_HEATPUMPIR_LIGHT" in defines
        assert expected_define in defines
        other_define = (
            "USE_HEATPUMPIR_VAILLANTVAI8_LIGHT"
            if expected_define == "USE_HEATPUMPIR_GREEYAP_LIGHT"
            else "USE_HEATPUMPIR_GREEYAP_LIGHT"
        )
        assert other_define not in defines
        assert expected_setter is not None
        assert expected_setter in main_cpp
    else:
        assert "USE_HEATPUMPIR_LIGHT" not in defines
        assert "USE_HEATPUMPIR_GREEYAP_LIGHT" not in defines
        assert "USE_HEATPUMPIR_VAILLANTVAI8_LIGHT" not in defines
        assert "->set_light(" not in main_cpp
