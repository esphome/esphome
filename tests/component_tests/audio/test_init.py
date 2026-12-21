"""Tests for the audio component's Opus pseudostack size validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import audio
from esphome.components.esp32 import (
    CONF_SDKCONFIG_OPTIONS,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32S3,
)
from esphome.const import CONF_FRAMEWORK, CONF_SIZE, KEY_ESP32, PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def _validate(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    size: int | None,
    floating_point: bool | None = None,
    sdkconfig_options: dict[str, str] | None = None,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: variant},
        full_config={
            KEY_ESP32: {
                CONF_FRAMEWORK: {CONF_SDKCONFIG_OPTIONS: sdkconfig_options or {}}
            }
        },
    )
    opus = {}
    if size is not None:
        opus[audio.CONF_PSEUDOSTACK] = {CONF_SIZE: size}
    if floating_point is not None:
        opus[audio.CONF_FLOATING_POINT] = floating_point
    config = audio.CONFIG_SCHEMA({audio.CONF_CODECS: {audio.CONF_OPUS: opus}})
    audio.FINAL_VALIDATE_SCHEMA(config)


@pytest.mark.parametrize(
    ("variant", "size", "floating_point", "sdkconfig_options"),
    [
        (VARIANT_ESP32, 16384, None, None),
        (VARIANT_ESP32S3, 16384, False, None),
        (VARIANT_ESP32S3, 60000, None, None),
        (VARIANT_ESP32, 60000, True, None),
        (VARIANT_ESP32S3, 240000, None, None),
        (VARIANT_ESP32S3, None, None, None),
        (VARIANT_ESP32, None, True, None),
        (VARIANT_ESP32S3, 16384, None, {"CONFIG_OPUS_FLOATING_POINT": "n"}),
        # floating_point overrides sdkconfig_options
        (VARIANT_ESP32, 16384, False, {"CONFIG_OPUS_FLOATING_POINT": "y"}),
    ],
)
def test_pseudostack_size_accepted(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    size: int | None,
    floating_point: bool | None,
    sdkconfig_options: dict[str, str] | None,
) -> None:
    _validate(set_core_config, variant, size, floating_point, sdkconfig_options)


@pytest.mark.parametrize(
    ("variant", "floating_point", "sdkconfig_options"),
    [
        (VARIANT_ESP32S3, None, None),
        (VARIANT_ESP32S3, True, None),
        (VARIANT_ESP32, True, None),
        (VARIANT_ESP32, None, {"CONFIG_OPUS_FLOATING_POINT": "y"}),
        # floating_point overrides sdkconfig_options
        (VARIANT_ESP32S3, True, {"CONFIG_OPUS_FLOATING_POINT": "n"}),
    ],
)
def test_floating_point_pseudostack_below_minimum(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    floating_point: bool | None,
    sdkconfig_options: dict[str, str] | None,
) -> None:
    with pytest.raises(cv.Invalid, match="at least 60000 bytes in floating point"):
        _validate(set_core_config, variant, 59999, floating_point, sdkconfig_options)


@pytest.mark.parametrize("size", [16383, 240001])
def test_pseudostack_size_out_of_range(
    set_core_config: SetCoreConfigCallable, size: int
) -> None:
    with pytest.raises(cv.Invalid):
        _validate(set_core_config, VARIANT_ESP32, size, False)


def test_without_opus(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: VARIANT_ESP32S3}
    )
    config = audio.CONFIG_SCHEMA({audio.CONF_CODECS: {audio.CONF_WAV: None}})
    audio.FINAL_VALIDATE_SCHEMA(config)
