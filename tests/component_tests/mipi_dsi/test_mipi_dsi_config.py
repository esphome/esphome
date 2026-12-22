"""Tests for mpi_dsi configuration validation."""

from collections.abc import Callable
import logging
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_SDKCONFIG_OPTIONS,
    VARIANT_ESP32P4,
    VARIANT_ESP32S3,
)
from esphome.components.mipi import (
    CONF_HSYNC_BACK_PORCH,
    CONF_HSYNC_FRONT_PORCH,
    CONF_HSYNC_PULSE_WIDTH,
    CONF_VSYNC_BACK_PORCH,
    CONF_VSYNC_FRONT_PORCH,
    CONF_VSYNC_PULSE_WIDTH,
)

# Importing the I/O expanders registers their pin schemas with
# pins.PIN_SCHEMA_REGISTRY so that models whose defaults reference expander-backed
# pins (e.g. SEEED-RETERMINAL-D1001 uses xl9535, the M5Stack Tab5 models use
# pi4ioe5v6408) can be validated by the mipi_dsi CONFIG_SCHEMA in this test.
import esphome.components.pi4ioe5v6408  # noqa: F401
import esphome.components.xl9535  # noqa: F401
from esphome.const import (
    CONF_DIMENSIONS,
    CONF_HEIGHT,
    CONF_INIT_SEQUENCE,
    CONF_WIDTH,
    KEY_ESP32,
    KEY_VARIANT,
    PlatformFramework,
)
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

TIMING_KEYS = (
    CONF_HSYNC_PULSE_WIDTH,
    CONF_HSYNC_BACK_PORCH,
    CONF_HSYNC_FRONT_PORCH,
    CONF_VSYNC_PULSE_WIDTH,
    CONF_VSYNC_BACK_PORCH,
    CONF_VSYNC_FRONT_PORCH,
)

# A plausible set of timing values for CUSTOM, which defines no defaults and
# therefore requires all six options (plus lane_bit_rate).
TIMINGS = {
    CONF_HSYNC_PULSE_WIDTH: 10,
    CONF_HSYNC_BACK_PORCH: 20,
    CONF_HSYNC_FRONT_PORCH: 20,
    CONF_VSYNC_PULSE_WIDTH: 10,
    CONF_VSYNC_BACK_PORCH: 10,
    CONF_VSYNC_FRONT_PORCH: 20,
}


def test_configuration_errors(set_core_config: SetCoreConfigCallable) -> None:
    """Test detection of invalid configuration"""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="expected a dictionary"):
        CONFIG_SCHEMA("a string")

    with pytest.raises(
        cv.Invalid, match=r"required key not provided @ data\['model'\]"
    ):
        CONFIG_SCHEMA({"id": "display_id"})

    with pytest.raises(
        cv.Invalid,
        match=r"required key not provided @ data\['lane_bit_rate'\]",
    ):
        CONFIG_SCHEMA(
            {
                "id": "display_id",
                "model": "custom",
                "init_sequence": [[0x36, 0x01]],
                "dimensions": {"width": 320, "height": 240},
                **TIMINGS,
            }
        )

    with pytest.raises(
        cv.Invalid, match=r"required key not provided @ data\['dimensions'\]"
    ):
        CONFIG_SCHEMA(
            {
                "id": "display_id",
                "model": "custom",
                "init_sequence": [[0x36, 0x01]],
                "lane_bit_rate": "1.5Gbps",
                **TIMINGS,
            }
        )

    with pytest.raises(
        cv.Invalid, match=r"required key not provided @ data\['init_sequence'\]"
    ):
        CONFIG_SCHEMA(
            {
                "model": "custom",
                "lane_bit_rate": "1.5Gbps",
                "dimensions": {"width": 320, "height": 240},
                **TIMINGS,
            }
        )

    # DSI displays cannot swap axes; enabling swap_xy reports a clear error.
    with pytest.raises(cv.Invalid, match="'swap_xy' is not supported by this model"):
        CONFIG_SCHEMA(
            {
                "model": "custom",
                "init_sequence": [[0xA0, 0x01]],
                "lane_bit_rate": "1.5Gbps",
                "dimensions": {"width": 320, "height": 240},
                "transform": {"mirror_x": True, "mirror_y": True, "swap_xy": True},
                **TIMINGS,
            }
        )


def test_configuration_success(set_core_config: SetCoreConfigCallable) -> None:
    """Test successful configuration validation."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA, MODELS

    # Custom model with all options
    CONFIG_SCHEMA(
        {
            "model": "custom",
            "pixel_mode": "16bit",
            "id": "display_id",
            "byte_order": "little_endian",
            "color_order": "rgb",
            "reset_pin": 12,
            "init_sequence": [[0xA0, 0x01]],
            "dimensions": {
                "width": 320,
                "height": 240,
            },
            "invert_colors": True,
            "transform": {"mirror_x": True, "mirror_y": True},
            "pclk_frequency": "40MHz",
            "lane_bit_rate": "1.5Gbps",
            "lanes": 2,
            "use_axis_flips": True,
            **TIMINGS,
        }
    )

    # Test all models, providing default values where necessary
    for name, model in MODELS.items():
        config = {"model": name}
        if model.initsequence is None:
            config[CONF_INIT_SEQUENCE] = [[0xA0, 0x01]]
        if not model.get_default(CONF_DIMENSIONS):
            config[CONF_DIMENSIONS] = {CONF_WIDTH: 400, CONF_HEIGHT: 300}
        if not model.get_default("lane_bit_rate"):
            config["lane_bit_rate"] = "1.5Gbps"
        if model.get_default(CONF_HSYNC_PULSE_WIDTH, None) is None:
            config.update(TIMINGS)
        CONFIG_SCHEMA(config)


def test_timing_options_required_without_model_default(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """CUSTOM defines no timing defaults, so the six timing options are required.

    A silent default would misconfigure the panel - there is no generic value
    that is correct for an unspecified display, so the config must provide
    them (along with lane_bit_rate, which is required for CUSTOM too).
    """
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA

    base = {
        "model": "CUSTOM",
        "init_sequence": [[0xA0, 0x01]],
        "dimensions": {CONF_WIDTH: 400, CONF_HEIGHT: 300},
        "lane_bit_rate": "1.5Gbps",
    }
    with pytest.raises(cv.Invalid, match="required key not provided"):
        CONFIG_SCHEMA(base)
    # Every one of the six timings is individually required, not just the
    # set as a whole.
    for key in TIMING_KEYS:
        missing = {k: v for k, v in TIMINGS.items() if k != key}
        with pytest.raises(
            cv.Invalid,
            match=rf"required key not provided @ data\['{key}'\]",
        ):
            CONFIG_SCHEMA({**base, **missing})
    config = CONFIG_SCHEMA({**base, **TIMINGS})
    for key in TIMING_KEYS:
        assert config[key] == TIMINGS[key]


def test_model_timing_defaults_are_kept(set_core_config: SetCoreConfigCallable) -> None:
    """A model that defines all six timings still applies them without a config."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA, MODELS

    with_default = [
        name
        for name, model in MODELS.items()
        if all(model.get_default(key, None) is not None for key in TIMING_KEYS)
    ]
    assert with_default, "expected at least one model with timing defaults"
    name = with_default[0]
    model = MODELS[name]
    config = {"model": name}
    if model.initsequence is None:
        config[CONF_INIT_SEQUENCE] = [[0xA0, 0x01]]
    if not model.get_default(CONF_DIMENSIONS):
        config[CONF_DIMENSIONS] = {CONF_WIDTH: 400, CONF_HEIGHT: 300}
    config = CONFIG_SCHEMA(config)
    for key in TIMING_KEYS:
        assert config[key] == model.get_default(key)


def test_deprecated_model_warning(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The deprecated M5Stack-Tab5-v2 alias warns and points at the replacement models."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA

    with caplog.at_level(logging.WARNING):
        CONFIG_SCHEMA({"id": "deprecated_display", "model": "M5Stack-Tab5-v2"})
    assert "M5STACK-TAB5-V2 is deprecated" in caplog.text
    # The warning names the replacement models so users know what to switch to.
    assert "M5STACK-TAB5-ST7123" in caplog.text

    # The replacement models validate without emitting a deprecation warning.
    caplog.clear()
    with caplog.at_level(logging.WARNING):
        CONFIG_SCHEMA({"id": "st7123_display", "model": "M5Stack-Tab5-ST7123"})
        CONFIG_SCHEMA({"id": "st7121_display", "model": "M5Stack-Tab5-ST7121"})
    assert "deprecated" not in caplog.text


def test_metadata_records_rotation(set_core_config: SetCoreConfigCallable) -> None:
    """A configured display rotation is recorded in the metadata.

    LVGL relies on this to flag a rotation set in the display config (see the
    mipi_spi tests for the end-to-end LVGL rejection).
    """
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )

    from esphome.components.display import get_display_metadata
    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA

    base = {
        "model": "custom",
        "init_sequence": [[0xA0, 0x01]],
        "lane_bit_rate": "1.5Gbps",
        "dimensions": {"width": 320, "height": 240},
        **TIMINGS,
    }
    config = CONFIG_SCHEMA({**base, "id": "rotated", "rotation": 90})
    assert get_display_metadata(config["id"]).rotation == 90

    config = CONFIG_SCHEMA({**base, "id": "unrotated"})
    assert get_display_metadata(config["id"]).rotation == 0


def test_code_generation(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """Test code generation for display."""

    main_cpp = generate_main(component_fixture_path("mipi_dsi.yaml"))
    assert (
        "alignas(mipi_dsi::MipiDsi) static unsigned char mipi_dsi__p4_nano__pstorage[sizeof(mipi_dsi::MipiDsi)];"
        in main_cpp
    )
    assert (
        "static mipi_dsi::MipiDsi *const p4_nano = reinterpret_cast<mipi_dsi::MipiDsi *>(mipi_dsi__p4_nano__pstorage);"
        in main_cpp
    )
    assert (
        "new(p4_nano) mipi_dsi::MipiDsi(800, 1280, display::COLOR_BITNESS_565, 16);"
        in main_cpp
    )
    seq = re.search(r"p4_nano->set_init_sequence\((\w+), \d+\);", main_cpp)
    assert seq is not None
    assert (
        f"static constexpr uint8_t {seq.group(1)}[] PROGMEM = "
        "{224, 1, 0, 225, 1, 147, 226, 1," in main_cpp
    )
    assert "p4_nano->set_lane_bit_rate(1500.0f);" in main_cpp
    assert "p4_nano->set_rotation(display::DISPLAY_ROTATION_90_DEGREES);" in main_cpp
    assert "p4_86->set_rotation(display::DISPLAY_ROTATION_0_DEGREES);" not in main_cpp
    assert "custom_id->set_rotation(display::DISPLAY_ROTATION_180_DEGREES);" in main_cpp
    # assert "backlight_id = new light::LightState(mipi_dsi_dsibacklight_id);" in main_cpp


def test_isr_cache_safe(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """The DSI interrupts run while flash is written, so the panel does not miss a frame."""
    generate_main(component_fixture_path("mipi_dsi.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert sdkconfig.get("CONFIG_LCD_DSI_ISR_CACHE_SAFE") is True


def test_isr_cache_safe_not_set_when_executing_from_psram(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """Code run from PSRAM does not wait for the flash, so the option is not needed."""
    generate_main(component_fixture_path("execute_from_psram.yaml"))
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert "CONFIG_LCD_DSI_ISR_CACHE_SAFE" not in sdkconfig


def test_unsupported_variant_reported_before_requirements(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """On an unsupported chip the variant error is shown, not the missing components."""
    from esphome.components.mipi_dsi.display import CONFIG_SCHEMA
    from esphome.core import CORE

    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )
    CORE.raw_config = {}

    with pytest.raises(cv.Invalid, match=r"This feature is only available on ESP32P4"):
        CONFIG_SCHEMA({"model": "SEEED-RETERMINAL-D1001"})


def test_brightness_in_init_sequence(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
) -> None:
    """The brightness option adds the 0x51 command to the init sequence."""

    main_cpp = generate_main(component_fixture_path("brightness.yaml"))

    def sequence(display_id: str) -> str:
        seq = re.search(rf"{display_id}->set_init_sequence\((\w+), \d+\);", main_cpp)
        assert seq is not None
        values = re.search(rf"{seq.group(1)}\[\] PROGMEM = \{{([^}}]*)\}}", main_cpp)
        assert values is not None
        return values.group(1)

    # The brightness command, 81 (0x51), follows INVOFF (0x20)
    assert "32, 0, 81, 1, 0, 0, 255, 17," in sequence("zero")
    assert "32, 0, 81, 1, 128, 0, 255, 17," in sequence("half")
    assert "32, 0, 0, 255, 17," in sequence("unset")
