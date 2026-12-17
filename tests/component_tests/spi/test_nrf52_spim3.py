"""Tests for the nRF52840 spi3 interface: selection, data rates, rx_delay and the devicetree overlay."""

import pytest

from esphome import config_validation as cv
from esphome.components.nrf52.const import VARIANT_NRF52832
from esphome.components.nrf52.framework import set_nrf52_variant
from esphome.components.spi import (
    CONF_INTERFACE,
    CONF_INTERFACE_INDEX,
    CONF_RX_DELAY,
    NRF52_SPIMS,
    SPI_DATA_RATE_SCHEMA,
    SPI_SINGLE_SCHEMA,
    _add_nrf52_spi_overlay,
    _final_validate,
    spi_device_schema,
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


def _validate_rx_delay(
    set_core_config: SetCoreConfigCallable, interfaces: list[str]
) -> None:
    """Resolve one bus per interface, then final validate a device with rx_delay on the last one."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    buses = validate_spi_config(
        [
            _bus(f"bus_{index}", interface, 11 + index * 8)
            for index, interface in enumerate(interfaces)
        ]
    )
    set_core_config(
        PlatformFramework.NRF52_ZEPHYR,
        full_config={
            "spi": buses,
            "spi_device_test": {
                CONF_SPI_ID: ID(f"bus_{len(buses) - 1}"),
                CONF_RX_DELAY: 1,
            },
        },
    )
    _final_validate(buses)


@pytest.mark.parametrize("interfaces", [["spi3"], ["any", "any"]])
def test_rx_delay_accepted_on_spi3(
    set_core_config: SetCoreConfigCallable, interfaces: list[str]
) -> None:
    _validate_rx_delay(set_core_config, interfaces)


@pytest.mark.parametrize(
    ("interface", "used"),
    [("spi2", "spi2"), ("any", "spi2"), ("software", "a software interface")],
)
def test_rx_delay_rejected_off_spi3(
    set_core_config: SetCoreConfigCallable, interface: str, used: str
) -> None:
    with pytest.raises(
        cv.Invalid, match=f"only available on spi3, but this device's bus uses {used}"
    ):
        _validate_rx_delay(set_core_config, [interface])


def test_rx_delay_rejected_off_nrf52(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={"variant": "ESP32", "board": "esp32dev"},
    )

    with pytest.raises(cv.Invalid, match="rx_delay"):
        spi_device_schema(False)({CONF_SPI_ID: "spi_bus", CONF_RX_DELAY: 1})


def test_rx_delay_range(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    with pytest.raises(cv.Invalid, match="rx_delay"):
        spi_device_schema(False)({CONF_SPI_ID: "spi_bus", CONF_RX_DELAY: 8})


def test_rx_delay_not_a_bus_option(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.NRF52_ZEPHYR)

    with pytest.raises(cv.Invalid, match="rx_delay"):
        SPI_SINGLE_SCHEMA(
            {
                CONF_CLK_PIN: "P0.19",
                CONF_MOSI_PIN: "P0.21",
                CONF_INTERFACE: "spi3",
                CONF_RX_DELAY: 1,
            }
        )


@pytest.mark.parametrize(
    ("data_rate", "valid"), [("8MHz", True), ("16MHz", False), ("32MHz", False)]
)
def test_software_bus_rate_limit(
    set_core_config: SetCoreConfigCallable, data_rate: str, valid: bool
) -> None:
    if valid:
        _validate_rate(set_core_config, "software", data_rate)
        return
    with pytest.raises(cv.Invalid, match="highest rate of a software SPI bus"):
        _validate_rate(set_core_config, "software", data_rate)


def test_spi3_overlay_has_high_drive(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_zephyr_core(set_core_config)

    _add_nrf52_spi_overlay(_bus("flash_spi", "spi3", 19), NRF52_SPIMS[1])

    overlay = zephyr_data()[KEY_OVERLAY][""]
    assert "&spi3 {" in overlay
    assert "nordic,drive-mode = <NRF_DRIVE_H0H1>;" in overlay
    assert "rx-delay" not in overlay
    assert "<NRF_PSEL(SPIM_SCK, 0, 19)>" in overlay


def test_spi2_overlay_has_standard_drive(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_zephyr_core(set_core_config)

    _add_nrf52_spi_overlay(_bus("radio_spi", "spi2", 11), NRF52_SPIMS[0])

    overlay = zephyr_data()[KEY_OVERLAY][""]
    assert "&spi2 {" in overlay
    assert "drive-mode" not in overlay
