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
    configs = _configs("SPI2_HOST", "SPI3_HOST")
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={spi_peripheral.DOMAIN: configs}
    )
    for config in configs:
        spi_peripheral._final_validate(config)


def test_duplicate_host_is_reported_on_the_later_instance(
    set_core_config: SetCoreConfigCallable,
) -> None:
    configs = _configs("SPI3_HOST", "SPI2_HOST", "SPI2_HOST")
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={spi_peripheral.DOMAIN: configs}
    )
    spi_peripheral._final_validate(configs[0])
    spi_peripheral._final_validate(configs[1])
    with pytest.raises(cv.Invalid, match="already used by 'bus_1'") as excinfo:
        spi_peripheral._final_validate(configs[2])
    assert excinfo.value.path == [spi_peripheral.CONF_HOST]
