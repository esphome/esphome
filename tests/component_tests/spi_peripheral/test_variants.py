"""Tests for spi_peripheral's per-variant SPI host selection."""

import pytest

from esphome import config_validation as cv
from esphome.components import spi_peripheral
from esphome.components.esp32 import KEY_VARIANT
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32S3,
)
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


def _set_variant(set_core_config: SetCoreConfigCallable, variant: str) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, platform_data={KEY_VARIANT: variant})


def test_second_host_available_on_dual_gpspi_variant(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_variant(set_core_config, VARIANT_ESP32S3)
    assert spi_peripheral._validate_host("SPI2_HOST") == "SPI2_HOST"
    assert spi_peripheral._validate_host("SPI3_HOST") == "SPI3_HOST"


def test_second_host_rejected_on_single_gpspi_variant(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_variant(set_core_config, VARIANT_ESP32C3)
    assert spi_peripheral._validate_host("SPI2_HOST") == "SPI2_HOST"
    with pytest.raises(cv.Invalid, match="Unknown value"):
        spi_peripheral._validate_host("SPI3_HOST")


@pytest.mark.parametrize(
    ("variant", "size", "accepted"),
    [
        (VARIANT_ESP32, 63, True),
        (VARIANT_ESP32, 64, False),
        (VARIANT_ESP32S3, 64, True),
    ],
)
def test_transaction_size_limit_per_variant(
    set_core_config: SetCoreConfigCallable, variant: str, size: int, accepted: bool
) -> None:
    _set_variant(set_core_config, variant)
    config = {spi_peripheral.CONF_TRANSACTION_SIZE: size}
    if accepted:
        assert spi_peripheral._validate_transaction_size(config) == config
    else:
        with pytest.raises(cv.Invalid, match="at most 63 on the original ESP32"):
            spi_peripheral._validate_transaction_size(config)


@pytest.mark.parametrize(
    ("variant", "enabled", "accepted"),
    [
        (VARIANT_ESP32, True, False),
        (VARIANT_ESP32, False, True),
        (VARIANT_ESP32S3, True, True),
    ],
)
def test_clk_glitch_filter_per_variant(
    set_core_config: SetCoreConfigCallable, variant: str, enabled: bool, accepted: bool
) -> None:
    _set_variant(set_core_config, variant)
    config = {spi_peripheral.CONF_CLK_GLITCH_FILTER: enabled}
    if accepted:
        assert spi_peripheral._validate_clk_glitch_filter(config) == config
    else:
        with pytest.raises(cv.Invalid, match="no glitch filter"):
            spi_peripheral._validate_clk_glitch_filter(config)
