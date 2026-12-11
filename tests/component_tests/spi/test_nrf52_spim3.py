"""Tests for the nRF52840 spi3 interface: selection, data rates, rx_delay and its devicetree overlay."""

import pytest

from esphome import config_validation as cv
from esphome.components.nrf52.const import VARIANT_NRF52832
from esphome.components.nrf52.framework import set_nrf52_variant
from esphome.components.spi import (
    CONF_INTERFACE,
    CONF_INTERFACE_INDEX,
    CONF_RX_DELAY,
    SPI_DATA_RATE_SCHEMA,
    SPI_SINGLE_SCHEMA,
    _add_nrf52_spi_overlay,
    _final_validate,
    validate_spi_config,
)
from esphome.components.zephyr import zephyr_data, zephyr_set_core_data
from esphome.components.zephyr.const import (
    BOOTLOADER_MCUBOOT,
    KEY_BOOTLOADER,
    KEY_OVERLAY,
)
from esphome.const import (
    CONF_BOARD,
    CONF_CLK_PIN,
    CONF_DATA_RATE,
    CONF_ID,
    CONF_INVERTED,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
    CONF_NUMBER,
    CONF_SPI_ID,
    PlatformFramework,
)
from esphome.core import ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def _pin(number: int) -> ConfigType:
    return {CONF_NUMBER: number, CONF_INVERTED: False}


def _bus(name: str, interface: str, first_pin: int, **extra: object) -> ConfigType:
    return {
        CONF_ID: ID(name, is_declaration=True, type="SPIComponent"),
        CONF_CLK_PIN: _pin(first_pin),
        CONF_MOSI_PIN: _pin(first_pin + 1),
        CONF_MISO_PIN: _pin(first_pin + 2),
        CONF_INTERFACE: interface,
        **extra,
    }


def _set_zephyr_core(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    zephyr_set_core_data(
        {CONF_BOARD: "adafruit_itsybitsy", KEY_BOOTLOADER: BOOTLOADER_MCUBOOT}
    )


def _validate_rate(
    set_core_config: SetCoreConfigCallable, interface: str, data_rate: str
) -> None:
    """Resolve one bus, then final validate a device on it at data_rate."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    (bus,) = validate_spi_config([_bus("spi_bus", interface, 19)])
    set_core_config(
        PlatformFramework.NRF52_ZEPHYR,
        full_config={
            "spi": [bus],
            "spi_device_test": {
                CONF_SPI_ID: ID("spi_bus"),
                CONF_DATA_RATE: SPI_DATA_RATE_SCHEMA(data_rate),
            },
        },
    )
    _final_validate([bus])


def test_nrf52840_second_hardware_bus_gets_spi3(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    first, second = validate_spi_config(
        [_bus("radio_spi", "any", 11), _bus("flash_spi", "any", 19)]
    )

    assert first[CONF_INTERFACE_INDEX] == 0
    assert second[CONF_INTERFACE_INDEX] == 1


def test_nrf52832_has_no_spi3(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    set_nrf52_variant(VARIANT_NRF52832)

    with pytest.raises(cv.Invalid, match="Unknown value 'spi3'"):
        SPI_SINGLE_SCHEMA(
            {
                CONF_CLK_PIN: "P0.19",
                CONF_MOSI_PIN: "P0.21",
                CONF_INTERFACE: "spi3",
            }
        )


@pytest.mark.parametrize("data_rate", ["8MHz", "16MHz", "32MHz"])
def test_spi3_accepts_fast_rates(
    set_core_config: SetCoreConfigCallable, data_rate: str
) -> None:
    _validate_rate(set_core_config, "spi3", data_rate)


@pytest.mark.parametrize(
    ("data_rate", "closest"), [("16MHz", "8MHz"), ("32MHz", "8MHz")]
)
def test_spi2_rejects_fast_rates(
    set_core_config: SetCoreConfigCallable, data_rate: str, closest: str
) -> None:
    with pytest.raises(cv.Invalid, match=f"closest is {closest}"):
        _validate_rate(set_core_config, "spi2", data_rate)


def test_spi3_rejects_rate_between_fast_steps(
    set_core_config: SetCoreConfigCallable,
) -> None:
    with pytest.raises(cv.Invalid, match="closest is 16MHz"):
        _validate_rate(set_core_config, "spi3", "20MHz")


def test_rx_delay_accepted_on_spi3(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    (bus,) = validate_spi_config([_bus("flash_spi", "spi3", 19, rx_delay=1)])

    assert bus[CONF_RX_DELAY] == 1


@pytest.mark.parametrize("interface", ["spi2", "software", "any"])
def test_rx_delay_rejected_off_spi3(
    set_core_config: SetCoreConfigCallable, interface: str
) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    with pytest.raises(cv.Invalid, match="'rx_delay' needs 'interface: spi3'"):
        validate_spi_config([_bus("flash_spi", interface, 19, rx_delay=1)])


def test_rx_delay_rejected_off_nrf52(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={"variant": "ESP32", "board": "esp32dev"},
    )

    with pytest.raises(cv.Invalid, match="rx_delay"):
        SPI_SINGLE_SCHEMA(
            {CONF_CLK_PIN: "GPIO18", CONF_MOSI_PIN: "GPIO23", CONF_RX_DELAY: 1}
        )


def test_rx_delay_range(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    with pytest.raises(cv.Invalid, match="rx_delay"):
        SPI_SINGLE_SCHEMA(
            {
                CONF_CLK_PIN: "P0.19",
                CONF_MOSI_PIN: "P0.21",
                CONF_INTERFACE: "spi3",
                CONF_RX_DELAY: 8,
            }
        )


def test_spi3_overlay_has_high_drive_and_rx_delay(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_zephyr_core(set_core_config)

    _add_nrf52_spi_overlay(_bus("flash_spi", "spi3", 19, rx_delay=1), "spi3")

    overlay = zephyr_data()[KEY_OVERLAY][""]
    assert "&spi3 {" in overlay
    assert "nordic,drive-mode = <NRF_DRIVE_H0H1>;" in overlay
    assert "rx-delay = <1>;" in overlay
    assert "<NRF_PSEL(SPIM_SCK, 0, 19)>" in overlay


def test_spi3_overlay_keeps_default_rx_delay(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_zephyr_core(set_core_config)

    _add_nrf52_spi_overlay(_bus("flash_spi", "spi3", 19), "spi3")

    assert "rx-delay" not in zephyr_data()[KEY_OVERLAY][""]


def test_spi2_overlay_has_standard_drive(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_zephyr_core(set_core_config)

    _add_nrf52_spi_overlay(_bus("radio_spi", "spi2", 11), "spi2")

    overlay = zephyr_data()[KEY_OVERLAY][""]
    assert "&spi2 {" in overlay
    assert "drive-mode" not in overlay
