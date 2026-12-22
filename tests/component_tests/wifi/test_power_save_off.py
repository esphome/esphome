"""Tests for wifi.force_power_save_off(), the hook platforms use to keep the
station out of power save."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import wifi
from esphome.core import CORE, EsphomeError


def test_reasons_accumulate_without_duplicates() -> None:
    """Every caller's reason is kept once; a repeated reason is not duplicated."""
    wifi.force_power_save_off("first")
    wifi.force_power_save_off("first")
    wifi.force_power_save_off("second")

    assert CORE.data[wifi.POWER_SAVE_OFF_REASONS_KEY] == ["first", "second"]


def test_forced_off_skips_the_setter_and_warns(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """With a reason recorded, power_save_mode is reported and not applied."""
    wifi.force_power_save_off("the platform cannot sleep")

    main_cpp = generate_main(component_config_path("custom.yaml"))

    assert "set_power_save_mode(" not in main_cpp
    assert (
        "power_save_mode LIGHT is not applied: the platform cannot sleep" in caplog.text
    )


def test_call_after_wifi_codegen_raises(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Once wifi has generated its code the hook cannot take effect any more."""
    generate_main(component_config_path("custom.yaml"))

    with pytest.raises(EsphomeError, match="before wifi generates its code"):
        wifi.force_power_save_off("too late")


def test_forced_off_default_mode_is_dropped_silently(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The ESP32 LIGHT default is not applied, and nothing warns about a mode the user never set."""
    wifi.force_power_save_off("the platform cannot sleep")

    main_cpp = generate_main(component_config_path("esp32_idf.yaml"))

    assert "set_power_save_mode(" not in main_cpp
    assert "is not applied" not in caplog.text


def test_default_mode_applied_without_reasons(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without a reason the ESP32 LIGHT default is applied as before."""
    main_cpp = generate_main(component_config_path("esp32_idf.yaml"))

    assert "set_power_save_mode(wifi::WIFI_POWER_SAVE_LIGHT)" in main_cpp
