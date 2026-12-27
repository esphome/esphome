"""Tests for the camera_encoder component."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import KEY_BOARD, VARIANT_ESP32P4, VARIANT_ESP32S3
from esphome.const import KEY_IDF_VERSION, KEY_VARIANT, PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

SUPPORTED_IDF_VERSION = cv.Version(6, 1, 1)


def _set_esp32p4(
    set_core_config: SetCoreConfigCallable,
    version: cv.Version = SUPPORTED_IDF_VERSION,
) -> None:
    """Set up an ESP32-P4 with PSRAM, which the hardware encoder needs."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_BOARD: "esp32-p4-evboard",
            KEY_VARIANT: VARIANT_ESP32P4,
            KEY_IDF_VERSION: version,
        },
    )
    CORE.loaded_integrations.add("psram")


def test_hardware_encoder_rejected_without_codec(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The hardware type is only accepted on chips with a JPEG codec."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-s3-devkitc-1", KEY_VARIANT: VARIANT_ESP32S3},
    )
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    with pytest.raises(
        cv.Invalid, match="The hardware JPEG encoder is only available on ESP32P4"
    ):
        CONFIG_SCHEMA({"type": "hardware"})


def test_hardware_encoder_defaults(set_core_config: SetCoreConfigCallable) -> None:
    """The hardware type fills in its own defaults on the ESP32-P4."""
    _set_esp32p4(set_core_config)
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    config = CONFIG_SCHEMA({"type": "hardware"})
    assert config["quality"] == 80
    assert config["buffer_size"] == 65536
    assert config["buffer_expand_size"] == 32768
    assert str(config["chroma_subsampling"]) == "4:2:0"


def test_hardware_encoder_requires_psram(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """ESP-IDF allocates the buffers of the codec in PSRAM only."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
    )
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="psram"):
        CONFIG_SCHEMA({"type": "hardware"})


def _final_validate_with_psram(
    set_core_config: SetCoreConfigCallable, encoder_type: str, disabled: bool
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32-p4-evboard", KEY_VARIANT: VARIANT_ESP32P4},
        full_config={"psram": {"disabled": disabled}},
    )
    from esphome.components.camera_encoder import FINAL_VALIDATE_SCHEMA

    FINAL_VALIDATE_SCHEMA({"type": encoder_type})


@pytest.mark.parametrize(
    ("encoder_type", "disabled"),
    [("hardware", False), ("esp32_camera", True)],
)
def test_final_validate_accepts_psram_state(
    set_core_config: SetCoreConfigCallable, encoder_type: str, disabled: bool
) -> None:
    """Enabled PSRAM suits the hardware type; the software type does not need it."""
    _final_validate_with_psram(set_core_config, encoder_type, disabled)


def test_hardware_encoder_refuses_disabled_psram(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """PSRAM that is configured but disabled cannot hold the buffers of the codec."""
    with pytest.raises(cv.Invalid, match="requires PSRAM to be enabled"):
        _final_validate_with_psram(set_core_config, "hardware", True)


@pytest.mark.parametrize(
    "version",
    [cv.Version(5, 5, 5), cv.Version(6, 0, 1), cv.Version(6, 1, 1)],
)
def test_hardware_encoder_accepts_fixed_driver(
    set_core_config: SetCoreConfigCallable, version: cv.Version
) -> None:
    """ESP-IDF releases whose driver checks the output buffer size are accepted."""
    _set_esp32p4(set_core_config, version)
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    CONFIG_SCHEMA({"type": "hardware"})


@pytest.mark.parametrize("version", [cv.Version(5, 5, 4), cv.Version(6, 0, 0)])
def test_hardware_encoder_refuses_faulty_driver(
    set_core_config: SetCoreConfigCallable, version: cv.Version
) -> None:
    """Older drivers write past the end of an output buffer that is too small."""
    _set_esp32p4(set_core_config, version)
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match="requires ESP-IDF"):
        CONFIG_SCHEMA({"type": "hardware"})


@pytest.mark.parametrize(
    ("value", "message"),
    [
        (14644, "quotes"),
        (14522, "quotes"),
        (14520, "quotes"),
        ("4:1:1", "Unknown value"),
    ],
)
def test_chroma_subsampling_rejected(
    set_core_config: SetCoreConfigCallable, value: int | str, message: str
) -> None:
    """A value YAML has read as a number, and an unknown one, are refused."""
    _set_esp32p4(set_core_config)
    from esphome.components.camera_encoder import CONFIG_SCHEMA

    with pytest.raises(cv.Invalid, match=message):
        CONFIG_SCHEMA({"type": "hardware", "chroma_subsampling": value})


def test_hardware_encoder_codegen(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The hardware type creates its encoder and buffer and enables the codec driver."""
    main_cpp = generate_main(component_config_path("hardware.yaml"))

    assert "camera_encoder::ESP32HardwareJPEGEncoderBuffer();" in main_cpp
    assert "->set_buffer_size(65536);" in main_cpp
    assert (
        "camera_encoder::ESP32HardwareJPEGEncoder(90, ::JPEG_DOWN_SAMPLING_YUV444,"
        in main_cpp
    )
    assert "set_buffer_expand_size(32768)" in main_cpp
    assert "USE_ESP32_HARDWARE_JPEG_ENCODER" in {d.name for d in CORE.defines}
    assert "USE_ESP32_CAMERA_JPEG_ENCODER" not in {d.name for d in CORE.defines}
