"""Tests for the ADC sensor component."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.adc.sensor import validate_config
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32S31
from esphome.const import KEY_FRAMEWORK_VERSION, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def test_adc_temperature_pin_is_deprecated(
    generate_main: Callable[[str | Path], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """`pin: TEMPERATURE` still works, but warns and points at internal_temperature."""
    main_cpp = generate_main("tests/component_tests/adc/test_adc_sensor.yaml")

    assert "adc_temperature->set_is_temperature();" in main_cpp
    assert "`pin: TEMPERATURE` is deprecated" in caplog.text
    assert "internal_temperature" in caplog.text
    assert "2027.2.0" in caplog.text


def test_adc_regular_pin_is_not_deprecated(
    generate_main: Callable[[str | Path], str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A normal ADC pin does not emit the temperature deprecation warning."""
    main_cpp = generate_main("tests/component_tests/adc/test_adc_sensor.yaml")

    assert "adc_voltage->set_is_temperature();" not in main_cpp
    assert caplog.text.count("`pin: TEMPERATURE` is deprecated") == 1


def test_adc_default_setters_are_not_emitted(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Raw, attenuation and sampling mode matching the C++ initializers are skipped."""
    main_cpp = generate_main("tests/component_tests/adc/test_adc_defaults.yaml")

    assert "adc_defaults->set_output_raw(" not in main_cpp
    assert "adc_defaults->set_attenuation(" not in main_cpp
    assert "adc_defaults->set_sampling_mode(" not in main_cpp
    assert "adc_defaults->set_sample_count(" not in main_cpp
    assert "adc_custom->set_output_raw(true);" in main_cpp
    assert "adc_custom->set_attenuation(ADC_ATTEN_DB_6);" in main_cpp
    assert "adc_custom->set_sampling_mode(adc::SamplingMode::MAX);" in main_cpp
    assert "adc_custom->set_sample_count(4);" in main_cpp


@pytest.mark.parametrize(
    ("version", "raw", "valid"),
    [
        (cv.Version(6, 1, 0), False, False),
        (cv.Version(6, 1, 0), True, True),
        (cv.Version(6, 1, 1), False, True),
    ],
)
def test_adc_s31_voltage_needs_idf_6_1_1(
    set_core_config: SetCoreConfigCallable,
    version: cv.Version,
    raw: bool,
    valid: bool,
) -> None:
    """ESP-IDF 6.1.0 cannot convert S31 samples to volts, so only raw readings are allowed there."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        core_data={KEY_FRAMEWORK_VERSION: version},
        platform_data={KEY_BOARD: "esp32-s31", KEY_VARIANT: VARIANT_ESP32S31},
    )
    config = {"pin": "GPIO50", "raw": raw, "attenuation": "0db"}
    if valid:
        validate_config(config)
    else:
        with pytest.raises(cv.Invalid, match="ESP-IDF 6.1.1"):
            validate_config(config)
