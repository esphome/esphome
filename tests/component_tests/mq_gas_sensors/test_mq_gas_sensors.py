"""Tests for the MQ gas sensors code generation."""

from collections.abc import Callable
import math
from pathlib import Path
import re
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.mq_gas_sensors import esp32_attenuation_input_max
from esphome.components.mq_gas_sensors.coefficients import (
    CUSTOM_TYPE,
    MQ_MAX_A,
    MQ_MAX_B,
    SENSOR_TYPES,
    requires_coefficients,
    resolve_sensor,
)
from esphome.components.mq_gas_sensors.sensor import (
    _KEY_GENERATED_ADC,
    CONFIG_SCHEMA,
    _auto_load,
)
from esphome.config import read_config
from esphome.const import ENTITY_CATEGORY_DIAGNOSTIC, PlatformFramework
from esphome.core import CORE, ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

ESP32_PLATFORM_DATA = {KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32}
ESP8266_PLATFORM_DATA = {KEY_BOARD: "nodemcuv2"}


def test_voltage_source_is_a_constructor_argument(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Every reading needs the sampler, so it is passed at construction."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert "new(mq8_boot) mq_gas_sensors::MQGasSensor(mq8_adc);" in main_cpp
    assert "new(mq4_fixed) mq_gas_sensors::MQGasSensor(mq8_adc);" in main_cpp
    assert "set_source(" not in main_cpp


def test_built_in_curve_reaches_the_sensor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The coefficients of the configured type/gas are compiled in."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert 'mq8_boot->set_type("MQ-8");' in main_cpp
    assert 'mq8_boot->set_gas("H2");' in main_cpp
    assert "mq8_boot->set_a(976.97f);" in main_cpp
    assert "mq8_boot->set_b(-0.688f);" in main_cpp
    assert (
        "mq8_boot->set_regression_method(mq_gas_sensors::RegressionMethod::REGRESSION_METHOD_EXPONENTIAL);"
        in main_cpp
    )
    assert "mq8_boot->set_ratio_in_clean_air(70.0f);" in main_cpp
    assert "mq8_boot->set_voltage_multiplier(3.0f);" in main_cpp
    assert "mq8_boot->set_samples(4);" in main_cpp
    assert "mq8_boot->set_calibration(true, 70.0f, 5000, 0, 5, true);" in main_cpp
    # A fixed R0 skips the boot calibration.
    assert "mq4_fixed->set_r0(10.0f);" in main_cpp
    assert "mq4_fixed->set_calibration(" not in main_cpp
    # The primary gas is assumed when `gas:` is not written.
    assert 'mq4_fixed->set_gas("CH4");' in main_cpp


def test_every_built_in_type_resolves() -> None:
    """Every gas in the table resolves to the coefficients the datasheet fit needs."""
    for type_key, definition in SENSOR_TYPES.items():
        # A type without published curves still resolves, from the user supplied
        # `coefficient_a:` / `coefficient_b:` values.
        gases = list(definition["gases"]) or [None]
        for gas in gases:
            if requires_coefficients(type_key):
                resolved = resolve_sensor(type_key, gas, a=36.0, b=-2.0)
            else:
                resolved = resolve_sensor(type_key, gas)
            assert resolved.a != 0.0
            assert resolved.max_ppm > 0.0


def test_every_curve_stays_within_the_firmware_clamp() -> None:
    """The device clamps `a` / `b`, so no resolved curve may promise more than that."""
    for type_key, definition in SENSOR_TYPES.items():
        for gas in definition["gases"]:
            resolved = resolve_sensor(type_key, gas)
            assert abs(resolved.a) <= MQ_MAX_A
            assert abs(resolved.b) <= MQ_MAX_B


def test_coefficients_the_firmware_clamps_are_resolved_to_the_clamp() -> None:
    """A user supplied coefficient above `MQ_MAX_A` is clamped, not silently dropped."""
    resolved = resolve_sensor(CUSTOM_TYPE, a=1e40, b=1000.0)
    assert resolved.a == MQ_MAX_A
    assert resolved.b == MQ_MAX_B


def test_mq3_has_no_ch4_curve() -> None:
    """The collected MQ-3 CH4 fit is unusable, so the combination fails the build."""
    assert "CH4" not in SENSOR_TYPES["MQ3"]["gases"]
    with pytest.raises(ValueError, match="MQ-3 has no curve for gas 'CH4'"):
        resolve_sensor("MQ3", "CH4")


def test_mq2_has_no_duplicate_ch4_curve() -> None:
    """The MQ-2 CH4 row repeated the CO coefficients, so the combination fails the build."""
    assert "CH4" not in SENSOR_TYPES["MQ2"]["gases"]
    with pytest.raises(ValueError, match="MQ-2 has no curve for gas 'CH4'"):
        resolve_sensor("MQ2", "CH4")


def test_clamped_coefficient_is_reported(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    """A user supplied coefficient the device has to clamp is not silently changed."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with caplog.at_level("WARNING"):
        CONFIG_SCHEMA(
            {
                "id": "custom",
                "name": "Custom",
                "sensor_type": "CUSTOM",
                "voltage": "mq8_adc",
                "coefficient_a": 1e40,
                "coefficient_b": 1000.0,
                "r0": 10.0,
            }
        )
    assert (
        "is outside the range the firmware evaluates and is clamped to" in caplog.text
    )
    assert f"clamped to {MQ_MAX_A:g}" in caplog.text
    assert f"clamped to {MQ_MAX_B:g}" in caplog.text


def test_non_finite_coefficient_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A non-finite coefficient is rejected before the device can drop the curve."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq136",
        "name": "MQ-136",
        "sensor_type": "MQ-136",
        "voltage": "mq8_adc",
        "coefficient_a": 36.0,
        "coefficient_b": -2.0,
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="must be a finite number"):
        CONFIG_SCHEMA({**base, "coefficient_a": float("nan")})
    with pytest.raises(cv.Invalid, match="must be a finite number"):
        CONFIG_SCHEMA(
            {**base, "name": "MQ-136 infinite", "coefficient_b": float("inf")}
        )


@pytest.mark.parametrize(
    "key",
    [
        "r0",
        "vcc",
        "rl",
        "ratio_in_clean_air",
        "voltage_multiplier",
        "adc_input_max",
        "adc_pin_max",
        "min_ppm",
        "max_ppm",
    ],
)
def test_non_finite_option_is_rejected(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    """Infinity makes every derived value zero or infinite; no field may accept it."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="must be a finite number"):
        CONFIG_SCHEMA({**base, key: float("inf")})


@pytest.mark.parametrize("key", ["r1", "r2"])
def test_non_finite_divider_resistor_is_rejected(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    """An infinite resistor makes the multiplier and every reading infinite."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="must be a finite number"):
        CONFIG_SCHEMA({**base, "voltage_divider": {key: float("inf")}})


def test_nan_noise_floor_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """`min_ppm` is the only signed float, so it is the only one NaN passed before."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="must be a finite number"):
        CONFIG_SCHEMA({**base, "min_ppm": float("nan")})


def test_correction_factor_must_keep_the_clean_air_ratio(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """MQ-135 reads RS/R0 = 3.6 in clean air, so a factor of -3.6 hides the sensor."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq135",
        "name": "MQ-135",
        "sensor_type": "MQ-135",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="clean air would no longer be"):
        CONFIG_SCHEMA({**base, "correction_factor": -3.6})
    config = CONFIG_SCHEMA({**base, "name": "MQ-135 shifted", "correction_factor": 0.5})
    assert config["correction_factor"] == 0.5


def test_correction_factor_follows_the_configured_ratio_mode(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """In `r0_rs` the firmware evaluates 1 / ratio_in_clean_air, not the datasheet RS/R0."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    # MQ-8 reads RS/R0 = 70 in clean air, so -0.5 leaves 69.5 there and passes; the
    # same factor moves the 1/70 the inverted mode evaluates below zero and does not.
    config = CONFIG_SCHEMA({**base, "correction_factor": -0.5})
    assert config["correction_factor"] == -0.5
    inverted = {
        **base,
        "name": "MQ-8 inverted",
        "ratio_mode": "r0_rs",
        "coefficient_a": 976.97,
        "coefficient_b": 0.688,
    }
    with pytest.raises(cv.Invalid, match="clean air would no longer be"):
        CONFIG_SCHEMA({**inverted, "correction_factor": -0.5})
    config = CONFIG_SCHEMA(
        {**inverted, "name": "MQ-8 trimmed", "correction_factor": -0.01}
    )
    assert config["correction_factor"] == -0.01


def test_mq8_h2_matches_the_reference_curve() -> None:
    """The MQ-8 H2 curve is the anchor of the component tests below."""
    resolved = resolve_sensor("MQ8", "H2")

    assert resolved.a == pytest.approx(976.97)
    assert resolved.b == pytest.approx(-0.688)
    assert resolved.method == "exponential"
    assert resolved.ratio_in_clean_air == pytest.approx(70.0)
    assert resolved.max_ppm == pytest.approx(10000.0)


def test_unknown_sensor_type_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="not a supported MQ sensor type"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-999",
                "voltage": "mq8_adc",
            }
        )


def test_coefficients_the_method_cannot_use_are_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The MQ-135 linear pair has a negative `a`, which exponential cannot take."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {"id": "mq135", "name": "MQ-135", "sensor_type": "MQ-135", "voltage": "adc"}
    with pytest.raises(
        cv.Invalid, match="the coefficients of MQ-135 are fitted for the linear curve"
    ):
        CONFIG_SCHEMA({**base, "regression_method": "exponential"})


def test_coefficients_matching_the_overridden_method_are_accepted(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    config = CONFIG_SCHEMA(
        {
            "id": "mq135",
            "name": "MQ-135",
            "sensor_type": "MQ-135",
            "voltage": "adc",
            "regression_method": "exponential",
            "coefficient_a": 110.47,
            "coefficient_b": -2.862,
        }
    )
    assert config["regression_method"] == "exponential"


def test_one_sided_coefficient_override_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Half a pair paired with the built-in half is a curve nobody fitted."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "voltage": "adc",
        "r0": 10.0,
    }
    with pytest.raises(
        cv.Invalid, match="set both 'coefficient_a:' and 'coefficient_b:'"
    ):
        CONFIG_SCHEMA({**base, "coefficient_a": 976.97})
    with pytest.raises(
        cv.Invalid, match="set both 'coefficient_a:' and 'coefficient_b:'"
    ):
        CONFIG_SCHEMA(
            {**base, "id": "mq8_b", "name": "MQ-8 b", "coefficient_b": -0.688}
        )


def test_empty_gas_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """An empty `gas:` must not quietly select the default gas of the type."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="gas must not be empty"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "gas": "",
                "voltage": "mq8_adc",
                "r0": 10.0,
            }
        )


def test_published_clean_air_ratios() -> None:
    """A placeholder ratio would make every calibrated reading wrong."""
    assert resolve_sensor("MQ131", "O3").ratio_in_clean_air == pytest.approx(1.0)
    assert resolve_sensor("MQ135", "NH3").ratio_in_clean_air == pytest.approx(3.6)
    # No published value: the sensor cannot guess one for a boot calibration.
    assert resolve_sensor("MQ137", "NH3").ratio_in_clean_air == 0.0
    assert resolve_sensor("MQ138", "TOLUENE").ratio_in_clean_air == 0.0


def test_calibration_requires_a_clean_air_ratio(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A type without a published ratio needs `ratio_in_clean_air:` to calibrate."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq137",
        "name": "MQ-137",
        "sensor_type": "MQ-137",
        "voltage": "mq8_adc",
    }
    with pytest.raises(cv.Invalid, match="has no published RS/R0 in clean air"):
        CONFIG_SCHEMA({**base, "calibration": {}})
    # The calibration's own ratio satisfies the requirement as well.
    assert CONFIG_SCHEMA(
        {
            **base,
            "id": "mq137_ratio",
            "name": "MQ-137 calibrated",
            "calibration": {"ratio_in_clean_air": 3.0},
        }
    )["calibration"]["ratio_in_clean_air"] == pytest.approx(3.0)


def test_unknown_gas_for_type_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="has no curve for gas"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "gas": "O3",
                "voltage": "mq8_adc",
            }
        )


def test_r0_and_calibration_are_exclusive() -> None:
    """A fixed R0 and a boot calibration cannot both define the reference."""
    with pytest.raises(cv.Invalid, match="Cannot specify more than one of"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "voltage": "mq8_adc",
                "r0": 9.5,
                "calibration": {"delay": "5s"},
            }
        )


def test_neither_r0_nor_calibration_is_allowed_for_the_action(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    """The persisted R0 or the runtime action can provide the reference later."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with caplog.at_level("WARNING"):
        config = CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "voltage": "mq8_adc",
            }
        )

    assert "neither 'r0:' nor 'calibration:'" in caplog.text
    assert "r0" not in config


def test_pin_creates_an_internal_adc(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """`pin:` owns its sampler: the hidden ADC feeds the sensor constructor."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert "new(mq8_pin) mq_gas_sensors::MQGasSensor(mq8_pin_internal_adc);" in main_cpp
    # The 20k/10k divider derives the multiplier from the wiring.
    assert "mq8_pin->set_voltage_multiplier(3.0f);" in main_cpp
    # `persist:` is the last calibration argument.
    assert "mq8_pin->set_calibration(true, 70.0f, 5000, 0, 5, true);" in main_cpp


def test_owned_adc_keeps_the_widest_range_by_default(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """`adc_attenuation:` is optional; without it the owned ADC is at 12 dB."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": 34,
        "voltage_divider": {"r1": 10.0, "r2": 2.0},
        "vcc": 5.0,
    }

    config = CONFIG_SCHEMA(dict(base))
    assert config[_KEY_GENERATED_ADC]["attenuation"] == "12db"

    config = CONFIG_SCHEMA({**base, "name": "MQ-8 at 6 dB", "adc_attenuation": "6db"})
    assert config[_KEY_GENERATED_ADC]["attenuation"] == "6db"


def test_adc_options_need_the_owned_pin(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """`adc_attenuation:` / `adc_samples:` describe the internal ADC of `pin:`."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {"id": "mq8", "name": "MQ-8", "sensor_type": "MQ-8", "voltage": "mq8_adc"}

    with pytest.raises(cv.Invalid, match="configures the internal ADC"):
        CONFIG_SCHEMA({**base, "adc_attenuation": "6db"})
    with pytest.raises(cv.Invalid, match="configures the internal ADC"):
        CONFIG_SCHEMA({**base, "name": "MQ-8 sampled", "adc_samples": 4})


def test_internal_adc_burst_is_bounded(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """`adc_samples:` multiplies the burst, so the product is what is bounded."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": 34,
        "voltage_divider": {"r1": 10.0, "r2": 2.0},
    }

    # 16 x 4 is the largest burst the bound allows.
    CONFIG_SCHEMA({**base, "sample_count": 16, "adc_samples": 4})
    with pytest.raises(cv.Invalid, match="times per reading"):
        CONFIG_SCHEMA(
            {
                **base,
                "id": "mq8_too_long",
                "name": "MQ-8 long burst",
                "sample_count": 16,
                "adc_samples": 255,
            }
        )


def test_sample_count_and_interval_stay_within_one_loop_pass(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A burst longer than a loop tick (or a shorter spacing) is rejected."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {"id": "mq8", "name": "MQ-8", "sensor_type": "MQ-8", "voltage": "mq8_adc"}

    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({**base, "sample_count": 17})
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({**base, "name": "MQ-8 fast", "sample_interval": "10ms"})


def test_text_sensor_is_only_loaded_for_the_log_mirror() -> None:
    """The log mirror is opt-in, so its platform is not linked without it."""
    base = {"id": "mq8", "pin": 34}
    assert _auto_load(base) == ["sensor", "voltage_sampler", "adc"]
    assert _auto_load({**base, "log_sensor": "mq8_logs"}) == [
        "sensor",
        "voltage_sampler",
        "adc",
        "text_sensor",
    ]


def test_log_mirror_define_follows_the_option(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The C++ mirror is compiled in only when a `log_sensor:` is configured."""
    generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert any(
        define.name == "USE_MQ_GAS_SENSORS_LOG_SENSOR" for define in CORE.defines
    )


def test_log_mirror_define_is_absent_without_the_option(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A configuration without `log_sensor:` must not compile the mirror in."""
    generate_main(component_config_path("no_log_sensor.yaml"))

    assert not any(
        define.name == "USE_MQ_GAS_SENSORS_LOG_SENSOR" for define in CORE.defines
    )


def _has_define(name: str) -> bool:
    return any(define.name == name for define in CORE.defines)


def test_calibration_define_follows_the_option(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The calibration and the persisted R0 are compiled in for a `calibration:`."""
    generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert _has_define("USE_MQ_GAS_SENSORS_CALIBRATION")


def test_calibration_define_is_absent_with_a_fixed_r0(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A fixed `r0:` without the action leaves the calibration code out."""
    main_cpp = generate_main(component_config_path("no_calibration.yaml"))

    assert not _has_define("USE_MQ_GAS_SENSORS_CALIBRATION")
    assert "set_preference_key" not in main_cpp


def test_calibrate_action_compiles_the_calibration_in(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The action calls into the calibration, so it asks for the code."""
    main_cpp = generate_main(component_config_path("action_only.yaml"))

    assert _has_define("USE_MQ_GAS_SENSORS_CALIBRATION")
    assert "start_calibration()" in main_cpp


def test_esp32_attenuation_ranges_follow_the_variant() -> None:
    """Each variant uses its documented measuring range and `auto` the widest."""
    assert esp32_attenuation_input_max(VARIANT_ESP32, "6db") == pytest.approx(1.75)
    assert esp32_attenuation_input_max(VARIANT_ESP32S3, "12db") == pytest.approx(3.1)
    assert esp32_attenuation_input_max(VARIANT_ESP32, "11db") == pytest.approx(2.45)
    assert esp32_attenuation_input_max(VARIANT_ESP32, "auto") == pytest.approx(2.45)


def test_variant_without_a_row_uses_the_narrowest_range(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An unverified variant gets the narrowest known range, not the S2 row."""
    with caplog.at_level("WARNING"):
        assert esp32_attenuation_input_max("ESP32P4", "12db") == pytest.approx(2.45)
    assert "ESP32P4" in caplog.text
    assert "narrowest known range" in caplog.text


def test_esp32_s31_owned_adc_uses_its_only_attenuation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The S31 ADC has a single attenuation, so the 12 dB default cannot apply."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s31", KEY_VARIANT: VARIANT_ESP32S31},
    )
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": 42,
        "voltage_divider": {"r1": 10.0, "r2": 1.0},
        "vcc": 5.0,
    }

    config = CONFIG_SCHEMA(dict(base))
    assert config[_KEY_GENERATED_ADC]["attenuation"] == "0db"

    with pytest.raises(cv.Invalid, match="single attenuation"):
        CONFIG_SCHEMA({**base, "name": "MQ-8 at 12 dB", "adc_attenuation": "12db"})


def test_declared_range_above_the_owned_adc_is_reported(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A declared `adc_input_max:` is authoritative, and reported above the range."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": 34,
        "vcc": 5.0,
        "adc_attenuation": "12db",
        "adc_input_max": 3.34,
    }
    # 5 V through the 10k/20k divider is 3.33 V: below the declared 3.34 V, above
    # the 2.45 V a 12 dB classic ESP32 measures, so the top of the reading clips.
    # The declaration is what the wiring is checked against, so it is accepted.
    with caplog.at_level("WARNING"):
        assert (
            CONFIG_SCHEMA({**base, "voltage_divider": {"r1": 10.0, "r2": 20.0}})
            is not None
        )
    assert "'adc_input_max: 3.34' is above the 2.45 V" in caplog.text

    # A divider that stays inside the range is accepted as well, and the
    # declaration is still reported: it is what the divider is measured against.
    caplog.clear()
    with caplog.at_level("WARNING"):
        CONFIG_SCHEMA(
            {
                **base,
                "name": "MQ-8 inside",
                "voltage_divider": {"r1": 20.0, "r2": 10.0},
            }
        )
    assert "'adc_input_max: 3.34' is above the 2.45 V" in caplog.text


def test_pin_range_follows_the_attenuation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The divider guard measures against the range of the configured attenuation."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    config = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": 34,
        "voltage_divider": {"r1": 10.0, "r2": 20.0},
        "vcc": 5.0,
        "adc_attenuation": "6db",
    }
    # 5 V through the divider is 3.33 V on the pin, above the 1.75 V a classic
    # ESP32 measures at 6 dB: the top of the range clips, so the wiring is refused.
    with pytest.raises(cv.Invalid, match="above the 1.75 V"):
        CONFIG_SCHEMA(dict(config))


def test_esp8266_pin_uses_the_fixed_input_range(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A0 is a 0 - 1.0 V input, so the ESP32 attenuation table does not describe it."""
    # Registers the ESP8266 pin schema, which `pin:` is validated against.
    import esphome.components.esp8266.gpio  # noqa: F401

    set_core_config(
        PlatformFramework.ESP8266_ARDUINO, platform_data=ESP8266_PLATFORM_DATA
    )
    config = {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "pin": "A0",
        "voltage_divider": {"r1": 10.0, "r2": 20.0},
        "vcc": 5.0,
    }
    # 5 V through the divider is 3.33 V on A0, above the 1.0 V it measures.
    with pytest.raises(cv.Invalid, match="above the 1.00 V"):
        CONFIG_SCHEMA(dict(config))


def test_voltage_source_range_is_checked(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """`voltage:` is measured against the sampler too, like an owned `pin:` is.

    A declared `adc_pin_max:` is the tolerance of the pin, not the range the
    sampler measures, so the attenuation of the sampler is still what the divider
    is checked against.
    """
    CORE.config_path = component_config_path("voltage_source_range.yaml")
    assert read_config({}) is None
    captured = capsys.readouterr()
    assert "above the 1.75 V measuring range of the sampler" in captured.out


def test_declared_range_is_authoritative_for_a_voltage_source(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A declared `adc_input_max:` is what a `voltage:` sampler is checked against."""
    CORE.config_path = component_config_path("declared_range_voltage_source.yaml")
    with caplog.at_level("WARNING"):
        assert read_config({}) is not None
    captured = capsys.readouterr()
    assert "above the 1.75 V measuring range of the sampler" not in captured.out
    assert "'adc_input_max: 3.34' is above the 1.75 V" in caplog.text


def test_voltage_source_burst_is_bounded(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """`sample_count` multiplies the `samples:` of the sampler `voltage:` names."""
    CORE.config_path = component_config_path("burst_voltage_source.yaml")
    assert read_config({}) is None
    captured = capsys.readouterr()
    assert "510 times per reading" in captured.out
    assert "lower 'sample_count:' or the sampler's 'samples:'" in captured.out


def test_external_sampler_range_is_reported(
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A sampler that is not an internal ADC has a range the YAML has to declare."""
    CORE.config_path = component_config_path("external_voltage_sampler.yaml")
    with caplog.at_level("WARNING"):
        config = read_config({})

    assert config is not None
    assert "declare 'adc_input_max:'" in caplog.text


def test_raw_adc_source_is_refused(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """An ADC sensor that reports counts instead of volts is not a voltage source."""
    CORE.config_path = component_config_path("raw_adc_source.yaml")
    assert read_config({}) is None
    captured = capsys.readouterr()
    assert "outputs raw counts" in captured.out


def test_diagnostics_and_log_are_owned_entities(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The mirrors of the measurement chain are created by the component itself."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    # The mirrors are child entities of the sensor - registered by the component
    # and marked as diagnostics, not wired to `sensor:` entries of the user.
    for entity_id, name in (
        ("mq8_ratio", "MQ-8 ratio"),
        ("mq8_rs", "MQ-8 RS"),
        ("mq8_voltage", "MQ-8 voltage"),
        ("mq8_correction", "MQ-8 T-RH correction"),
        ("mq8_r0", "MQ-8 R0"),
    ):
        assert (
            f'esphome::Application::configure_sensor({entity_id}, ESPHOME_PSTR("{name}")'
            in main_cpp
        )
    assert (
        'esphome::Application::configure_text_sensor(mq8_logs, ESPHOME_PSTR("MQ-8 logs")'
        in main_cpp
    )
    assert "// category:diagnostic" in main_cpp
    assert "template__mq8_ratio" not in main_cpp

    assert "mq8_pin->set_ratio_sensor(mq8_ratio);" in main_cpp
    assert "mq8_pin->set_rs_sensor(mq8_rs);" in main_cpp
    assert "mq8_pin->set_voltage_sensor(mq8_voltage);" in main_cpp
    assert "mq8_pin->set_correction_sensor(mq8_correction);" in main_cpp
    assert "mq8_pin->set_r0_sensor(mq8_r0);" in main_cpp
    assert "mq8_pin->set_log_sensor(mq8_logs);" in main_cpp
    assert "mq8_pin->set_log_ppm(true);" in main_cpp
    # The linked T/RH sensors switch the compensation on.
    assert (
        "mq8_pin->set_correction_mode(mq_gas_sensors::CorrectionMode::CORRECTION_MODE_MQDATASCIENCE);"
        in main_cpp
    )
    assert "mq8_pin->set_temperature_source(mq8_temperature);" in main_cpp
    assert "mq8_pin->set_humidity_source(mq8_humidity);" in main_cpp


def test_custom_coefficients_reach_the_sensor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Types without built-in curves take `coefficient_a/b` from the YAML."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert "mq136_custom->set_a(36.0f);" in main_cpp
    assert "mq136_custom->set_b(-2.0f);" in main_cpp
    assert (
        "mq136_custom->set_regression_method(mq_gas_sensors::RegressionMethod::REGRESSION_METHOD_LINEAR);"
        in main_cpp
    )
    assert (
        "mq136_custom->set_ratio_mode(mq_gas_sensors::RatioMode::RATIO_MODE_R0_RS);"
        in main_cpp
    )
    assert "mq136_custom->set_min_ppm(1.0f);" in main_cpp
    assert "mq136_custom->set_max_ppm(200.0f);" in main_cpp


def test_diagnostics_default_to_the_diagnostic_category(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A mirror is a diagnostic entity with a unit of its own, without being asked."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    config = CONFIG_SCHEMA(
        {
            "id": "mq8",
            "name": "MQ-8",
            "sensor_type": "MQ-8",
            "voltage": "mq8_adc",
            "rs_sensor": {"name": "MQ-8 RS"},
            "log_sensor": {"name": "MQ-8 logs"},
        }
    )

    assert config["rs_sensor"]["entity_category"] == ENTITY_CATEGORY_DIAGNOSTIC
    assert config["rs_sensor"]["unit_of_measurement"] == "kOhm"
    assert config["rs_sensor"]["accuracy_decimals"] == 3
    assert config["log_sensor"]["entity_category"] == ENTITY_CATEGORY_DIAGNOSTIC


def test_calibration_action_reaches_the_sensor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """`mq_gas_sensors.calibrate_r0` runs the calibration from an automation."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert "::mq8_boot->start_calibration();" in main_cpp


def test_a_bad_pin_is_reported_as_a_pin(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """`pin:` is validated before the divider guard, so the pin is what fails."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="Cannot resolve pin name"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "pin": "NOT_A_PIN",
            }
        )


def test_mqdatascience_curve_reaches_the_sensor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The alternative dataset replaces the built-in coefficients."""
    main_cpp = generate_main(component_config_path("mq_gas_sensors.yaml"))

    assert "mq8_curve->set_a(18391.5667f);" in main_cpp
    assert "mq8_curve->set_b(-1.4494f);" in main_cpp
    assert (
        "mq8_curve->set_regression_method(mq_gas_sensors::RegressionMethod::REGRESSION_METHOD_INVERSE);"
        in main_cpp
    )
    assert "mq8_curve->set_max_ppm(20000.0f);" in main_cpp


def test_mq131_ozone_rises_with_the_sensor_resistance() -> None:
    """RS of the MQ-131 grows with ozone, and the range is 0.01 - 1 ppm."""
    resolved = resolve_sensor("MQ131", "O3")
    assert resolved.method == "linear"
    assert resolved.max_ppm == pytest.approx(1.0)

    def ppm(ratio: float) -> float:
        return 10 ** ((math.log10(ratio) - resolved.b) / resolved.a)

    # The reference fit gives ppb; clean air is near the bottom of the range.
    assert ppm(1.0) == pytest.approx(10 ** (0.4708 / 0.41195) / 1000, rel=1e-4)
    assert 0.01 < ppm(1.0) < ppm(3.0) < 1.0


@pytest.mark.parametrize(
    ("gas", "mg_per_l_a", "molar_mass"),
    [
        ("ALCOHOL", 0.3934, 46.07),
        ("BENZENE", 4.8387, 78.11),
        ("CO", 521853.0, 28.01),
        ("HEXANE", 7585.3, 86.18),
        ("LPG", 44771.0, 51.11),
    ],
)
def test_mq3_curves_are_converted_to_ppm(
    gas: str, mg_per_l_a: float, molar_mass: float
) -> None:
    """The MQ-3 fits give mg/L: every gas has to be scaled to ppm."""
    resolved = resolve_sensor("MQ3", gas)

    assert resolved.a == pytest.approx(mg_per_l_a * 24450 / molar_mass)


@pytest.mark.parametrize(("sensor_type", "expected"), [("MQ-131", 3), ("MQ-8", 1)])
def test_default_accuracy_follows_the_range(
    set_core_config: SetCoreConfigCallable, sensor_type: str, expected: int
) -> None:
    """One decimal cannot show a range that ends at 1 ppm."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq",
        "name": "MQ",
        "sensor_type": sensor_type,
        "voltage": "mq8_adc",
        "r0": 10.0,
    }

    assert CONFIG_SCHEMA(dict(base))["accuracy_decimals"] == expected
    config = CONFIG_SCHEMA({**base, "name": "MQ set", "accuracy_decimals": 2})
    assert config["accuracy_decimals"] == 2


def test_r0_rs_needs_a_matching_curve(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The built-in curves are fitted to RS/R0 and run backwards on R0/RS."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)

    with pytest.raises(cv.Invalid, match="needs a curve fitted against R0/RS"):
        CONFIG_SCHEMA(
            {
                "id": "mq8",
                "name": "MQ-8",
                "sensor_type": "MQ-8",
                "voltage": "mq8_adc",
                "r0": 10.0,
                "ratio_mode": "r0_rs",
            }
        )


@pytest.mark.parametrize(
    ("given", "milliseconds"), [("2h", 7200000), ("never", 4294967295)]
)
def test_source_timeout_is_accepted(
    set_core_config: SetCoreConfigCallable, given: str, milliseconds: int
) -> None:
    """A source that only publishes changes needs its own staleness limit."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)

    config = CONFIG_SCHEMA(
        {
            **_base_entry(),
            "temperature": "air_temperature",
            "humidity": "air_humidity",
            "source_timeout": given,
        }
    )

    assert config["source_timeout"].total_milliseconds == milliseconds


@pytest.mark.parametrize(
    ("extra", "message"),
    [
        ({"source_timeout": "1h"}, "has no effect without"),
        (
            {
                "temperature": "air_temperature",
                "humidity": "air_humidity",
                "source_timeout": "0s",
            },
            "value must be at least",
        ),
    ],
)
def test_source_timeout_is_checked(
    set_core_config: SetCoreConfigCallable, extra: dict[str, str], message: str
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)

    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA({**_base_entry(), **extra})


def test_two_owned_pins_without_ids_do_not_collide(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """An omitted id: is assigned late, so two hidden ADCs must not share one."""
    main_cpp = generate_main(component_config_path("two_owned_pins.yaml"))

    sources = re.findall(r"MQGasSensor\((\w+)\)", main_cpp)
    assert len(sources) == 2
    assert len(set(sources)) == 2


def test_ads1115_burst_is_bounded(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    """A burst of slow external conversions is refused, not run in one loop pass."""
    CORE.config_path = component_config_path("ads1115_burst.yaml")
    assert read_config({}) is None
    captured = capsys.readouterr()
    assert "waits 2016 ms on the ADS1115" in captured.out
    assert "raise the sampler's 'sample_rate:'" in captured.out


def _base_entry() -> dict:
    return {
        "id": "mq8",
        "name": "MQ-8",
        "sensor_type": "MQ-8",
        "gas": "H2",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }


def test_incomplete_ambient_links_are_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Both ambient values are needed, so half a link is a configuration error."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="must be linked together"):
        CONFIG_SCHEMA({**_base_entry(), "temperature": "air_temperature"})


def test_explicit_compensation_needs_sources(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Asking for the compensation without a source to correct with cannot work."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="needs ambient measurements"):
        CONFIG_SCHEMA({**_base_entry(), "correction_mode": "mqdatascience"})


def test_compensation_on_a_type_without_a_model_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The model exists only for the types whose coefficients were fitted with it."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq9",
        "name": "MQ-9",
        "sensor_type": "MQ-9",
        "gas": "CO",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(
        cv.Invalid, match="has no temperature/humidity correction model"
    ):
        CONFIG_SCHEMA(
            {
                **base,
                "correction_mode": "mqdatascience",
                "temperature": "air_temperature",
                "humidity": "air_humidity",
            }
        )


def test_curve_without_that_dataset_is_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A dataset name the type/gas pair does not define cannot be selected."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "id": "mq9",
        "name": "MQ-9",
        "sensor_type": "MQ-9",
        "gas": "CO",
        "voltage": "mq8_adc",
        "r0": 10.0,
    }
    with pytest.raises(cv.Invalid, match="has no 'mqdatascience' curve"):
        CONFIG_SCHEMA({**base, "curve": "mqdatascience"})


def test_curve_and_explicit_coefficients_conflict(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The dataset defines its own coefficients, so both at once is ambiguous."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    with pytest.raises(cv.Invalid, match="remove the explicit"):
        CONFIG_SCHEMA(
            {
                **_base_entry(),
                "curve": "mqdatascience",
                "coefficient_a": 10.0,
                "coefficient_b": 2.0,
            }
        )


def test_preference_key_identifies_the_hardware() -> None:
    """A stored R0 belongs to one sensor, sampler and compensation model."""
    from esphome.components.mq_gas_sensors.sensor import _preference_key

    base = {
        "vcc": 5.0,
        "multiplier": 1.5,
        "rl": 7.5,
        "ratio_in_clean_air": 70.0,
        "sensor_type": "MQ8/H2",
        "sampler": "pin:34",
        "correction_mode": "none",
    }
    key = _preference_key(**base)
    assert key == _preference_key(**base)
    assert key != _preference_key(**{**base, "sensor_type": "MQ9/LPG"})
    assert key != _preference_key(**{**base, "sampler": "voltage:mq_adc"})
    assert key != _preference_key(**{**base, "correction_mode": "mqdatascience"})
    assert key != _preference_key(**{**base, "vcc": 3.3})


def test_key_of_an_own_pin_does_not_depend_on_its_spelling(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    """``GPIO34``, ``34`` and ``{number: 34}`` are one input, GPIO35 is another."""

    def key(pin: str, name: str) -> list[str]:
        path = tmp_path / f"{name}.yaml"
        path.write_text(
            f"""
esphome:
  name: test

esp32:
  board: esp32dev

sensor:
  - platform: mq_gas_sensors
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    pin: {pin}
    voltage_divider:
      r1: 20.0
      r2: 10.0
    calibration:
      persist: true
""".lstrip(),
            encoding="utf-8",
        )
        CORE.reset()
        return re.findall(r"set_preference_key\((\d+)", generate_main(path))

    before = key("GPIO34", "name")
    assert before
    assert key("34", "number") == before
    assert key("{number: 34}", "mapping") == before
    assert key("GPIO35", "other") != before


def test_stored_r0_is_not_restored_after_the_adc_moves_to_another_pin(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
) -> None:
    """A named ADC keeps its ID when its pin changes, but not the persistence key."""

    def keys(config_path: Path) -> list[str]:
        CORE.reset()
        main_cpp = generate_main(config_path)
        return re.findall(r"set_preference_key\((\d+)", main_cpp)

    original = component_config_path("mq_gas_sensors.yaml")
    text = original.read_text(encoding="utf-8")
    assert "pin: GPIO34" in text
    moved = tmp_path / "moved.yaml"
    moved.write_text(text.replace("pin: GPIO34", "pin: GPIO35"), encoding="utf-8")

    before = keys(original)
    assert before
    assert keys(original) == before
    assert keys(moved) != before


def test_stored_r0_is_not_restored_after_the_ads1115_hub_changes_address(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
) -> None:
    """The ADS1115 sensor keeps its ID when its hub moves to another I2C address."""

    def key(text: str, name: str) -> list[str]:
        path = tmp_path / name
        path.write_text(text, encoding="utf-8")
        CORE.reset()
        return re.findall(r"set_preference_key\((\d+)", generate_main(path))

    text = component_config_path("ads1115_burst.yaml").read_text(encoding="utf-8")
    # The fixture is a burst that has to fail validation: one conversion fits.
    text = text.replace("sample_count: 16", "sample_count: 1").replace(
        "    r0: 10.0", "    calibration:\n      persist: true"
    )
    before = key(text, "ads_48.yaml")
    assert before
    assert key(text, "ads_48_again.yaml") == before
    assert key(text.replace("address: 0x48", "address: 0x49"), "ads_49.yaml") != before
    assert key(text.replace("sda: GPIO21", "sda: GPIO25"), "ads_sda.yaml") != before
    # How the bus is scanned or clocked is not different hardware either: a new
    # key would recalibrate, possibly with gas present.
    for setting in ("scan: false", "frequency: 100kHz"):
        tuned = text.replace("scl: GPIO22", f"scl: GPIO22\n  {setting}")
        assert tuned != text
        assert key(tuned, "ads_tuned.yaml") == before
    slower = text.replace("sample_rate: 8", "sample_rate: 16")
    assert slower != text
    assert key(slower, "ads_rate.yaml") == before
    # A setting a later release might add, filled in with a default, is not
    # hardware: only the include list counts.
    assert key(text.replace("gain: 6.144", "gain: 4.096"), "ads_gain.yaml") != before
    assert (
        key(text.replace("multiplexer: A0_GND", "multiplexer: A1_GND"), "ads_mux.yaml")
        != before
    )
    # A different name of the sampler is not different hardware.
    assert key(text.replace("MQ AO voltage", "Renamed"), "ads_name.yaml") == before
    assert key(text.replace("mq_ads_adc", "renamed_adc"), "ads_id.yaml") == before


def test_renaming_a_single_input_sampler_keeps_the_key(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    """An MCP3221 has one input, so its address identifies it without the ID."""

    def key(sampler_id: str, address: str) -> list[str]:
        path = tmp_path / f"{sampler_id}_{address}.yaml"
        path.write_text(
            f"""
esphome:
  name: test

esp32:
  board: esp32dev

i2c:
  sda: GPIO21
  scl: GPIO22

sensor:
  - platform: mcp3221
    id: {sampler_id}
    name: Source
    address: {address}

  - platform: mq_gas_sensors
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    voltage: {sampler_id}
    voltage_divider:
      r1: 20.0
      r2: 10.0
    calibration:
      persist: true
""".lstrip(),
            encoding="utf-8",
        )
        CORE.reset()
        return re.findall(r"set_preference_key\((\d+)", generate_main(path))

    before = key("first_source", "0x48")
    assert before
    assert key("second_source", "0x48") == before
    assert key("first_source", "0x49") != before


def test_id_identifies_a_source_this_component_does_not_know(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Sources with no setting that names an input differ only in their ID."""
    from esphome.components.mq_gas_sensors import sensor

    monkeypatch.setattr(
        sensor, "_declaring_blocks", lambda _: [{"platform": "external_adc"}]
    )

    def identity(sampler_id: str) -> str:
        return sensor._sampler_identity({"voltage": ID(sampler_id)})

    assert identity("first_source") != identity("second_source")


def test_filters_may_refer_to_the_diagnostics_of_the_sensor(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    """A lambda filter that reads a diagnostic must not stall the code generation."""
    config = tmp_path / "filter_on_diagnostic.yaml"
    config.write_text(
        """
esphome:
  name: test

esp32:
  board: esp32dev

sensor:
  - platform: mq_gas_sensors
    id: mq_filtered
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    pin: GPIO34
    voltage_divider:
      r1: 20.0
      r2: 10.0
    r0: 10.0
    ratio_sensor:
      id: mq_ratio
      name: MQ ratio
    filters:
      - lambda: return x * id(mq_ratio).state;
""".lstrip(),
        encoding="utf-8",
    )

    main_cpp = generate_main(config)

    assert "mq_ratio" in main_cpp
    assert "set_ratio_sensor" in main_cpp


def test_diagnostic_filters_may_refer_to_a_later_diagnostic(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    """A diagnostic that reads one created after it must not stall the generation."""
    config = tmp_path / "diagnostic_filters.yaml"
    config.write_text(
        """
esphome:
  name: test

esp32:
  board: esp32dev

sensor:
  - platform: mq_gas_sensors
    id: mq_chained
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    pin: GPIO34
    voltage_divider:
      r1: 20.0
      r2: 10.0
    r0: 10.0
    ratio_sensor:
      id: mq_ratio
      name: MQ ratio
      filters:
        - lambda: return x * id(mq_r0).state;
    r0_sensor:
      id: mq_r0
      name: MQ R0
""".lstrip(),
        encoding="utf-8",
    )

    main_cpp = generate_main(config)

    assert "set_ratio_sensor" in main_cpp
    assert "set_r0_sensor" in main_cpp


@pytest.mark.parametrize(
    ("duration", "sample_interval", "valid"),
    [
        ("0s", "20ms", True),
        ("1s", "20ms", True),
        ("40ms", "20ms", False),
        ("999ms", "20ms", False),
        ("1s", "500ms", False),
        ("1500ms", "500ms", True),
    ],
)
def test_calibration_duration_leaves_room_for_two_samples(
    duration: str, sample_interval: str, valid: bool
) -> None:
    """A window too short for two samples would fail and be retried for ever."""
    config = {
        **_base_entry(),
        "sample_interval": sample_interval,
        "calibration": {"duration": duration},
    }
    config.pop("r0", None)
    if valid:
        CONFIG_SCHEMA(config)
        return
    with pytest.raises(cv.Invalid, match="too short to take two samples"):
        CONFIG_SCHEMA(config)


@pytest.mark.parametrize(
    ("delta", "expected"),
    [
        ("auto", "set_clean_air_delta_auto()"),
        ("52.6", "set_clean_air_delta(52.6f)"),
        (
            "!lambda return id(mq_ratio).state;",
            "set_clean_air_delta_source([]() -> float",
        ),
    ],
)
def test_clean_air_delta(
    delta: str,
    expected: str,
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    """A delta may be computed, fixed or read from another value at run time."""
    config = tmp_path / "delta.yaml"
    config.write_text(
        f"""
esphome:
  name: test

esp32:
  board: esp32dev

sensor:
  - platform: mq_gas_sensors
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    pin: GPIO34
    voltage_divider:
      r1: 20.0
      r2: 10.0
    r0: 10.0
    clean_air_delta: {delta}
    ratio_sensor:
      id: mq_ratio
      name: MQ ratio
""".lstrip(),
        encoding="utf-8",
    )

    main_cpp = generate_main(config)

    assert expected in main_cpp


@pytest.mark.parametrize("delta", [-1, "nan", "none"])
def test_clean_air_delta_rejects_what_is_not_a_delta(delta: Any) -> None:
    from esphome.components.mq_gas_sensors.sensor import _clean_air_delta

    with pytest.raises(cv.Invalid):
        _clean_air_delta(delta)


def test_correction_factor_is_checked_against_the_ambient_compensation(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """-3 leaves MQ-135 clean air (3.6) on the curve until it is compensated."""
    set_core_config(PlatformFramework.ESP32_IDF, platform_data=ESP32_PLATFORM_DATA)
    base = {
        "name": "MQ-135",
        "sensor_type": "MQ-135",
        "pin": "GPIO34",
        "voltage_divider": {"r1": 20.0, "r2": 10.0},
        "correction_factor": -3.0,
    }
    ambient = {"temperature": "room_temperature", "humidity": "room_humidity"}
    assert CONFIG_SCHEMA({**base})["correction_factor"] == -3.0
    with pytest.raises(cv.Invalid, match="under ambient compensation"):
        CONFIG_SCHEMA({**base, "name": "compensated", **ambient})
    CONFIG_SCHEMA({**base, "name": "opted out", "correction_mode": "none", **ambient})


def test_ads1118_temperature_sensor_is_not_a_voltage_source(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    """Its ``sample()`` returns degC, which would be read as volts."""

    def validate(sampler: str) -> ConfigType | None:
        path = tmp_path / "ads1118.yaml"
        path.write_text(
            f"""
esphome:
  name: test

esp32:
  board: esp32dev

spi:
  clk_pin: GPIO18
  mosi_pin: GPIO23
  miso_pin: GPIO19

ads1118:
  cs_pin: GPIO5

sensor:
  - platform: ads1118
    id: source
    name: Source
{sampler}
  - platform: mq_gas_sensors
    name: MQ-8 H2
    sensor_type: MQ-8
    gas: H2
    voltage: source
    voltage_divider:
      r1: 20.0
      r2: 10.0
    adc_input_max: 4.0
    r0: 10.0
""".lstrip(),
            encoding="utf-8",
        )
        CORE.reset()
        CORE.config_path = path
        return read_config({})

    assert validate("    multiplexer: A0_GND\n    gain: 4.096\n") is not None
    assert validate("    type: temperature\n") is None
    assert "does not read a voltage" in capsys.readouterr().out
