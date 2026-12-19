"""Tests for spi_peripheral's cross-instance SPI host conflict check."""

import pytest

from esphome import config_validation as cv
from esphome.components import spi_peripheral
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _configs(*hosts: str) -> list[ConfigType]:
    return [
        {CONF_ID: ID(f"bus_{i}"), spi_peripheral.CONF_HOST: host}
        for i, host in enumerate(hosts)
    ]


def test_distinct_hosts_are_accepted(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={spi_peripheral.DOMAIN: _configs("SPI2_HOST", "SPI3_HOST")},
    )
    spi_peripheral._final_validate({})


def test_duplicate_host_is_rejected(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={spi_peripheral.DOMAIN: _configs("SPI2_HOST", "SPI2_HOST")},
    )
    with pytest.raises(cv.Invalid, match="already used"):
        spi_peripheral._final_validate({})
