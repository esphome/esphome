"""Tests for the sx1231 config validation and its platforms' final validation."""

from collections.abc import Callable
import copy
from typing import Any

import pytest

from esphome.components import sx1231
from esphome.components.packet_transport import validate_packet_transport_sensor
from esphome.components.sx1231 import packet_interface, packet_transport
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MISO_PIN,
    CONF_MOSI_PIN,
    CONF_SPI_ID,
    PlatformFramework,
)
from esphome.core import ID
from esphome.schema_extractors import SCHEMA_EXTRACT
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

RADIO_ID = "radio"
BUS_ID = "spi_bus"
TRANSPORT_ID = "transport"
PROVIDERS = [{"name": "other-device"}]


def _radio(**options: Any) -> ConfigType:
    """A radio config as the schema leaves it: FSK packet mode with a two byte sync word."""
    return {
        CONF_ID: ID(RADIO_ID, is_declaration=True, type="sx1231"),
        CONF_SPI_ID: ID(BUS_ID, is_declaration=False, type="spi"),
        "bandwidth": "125_0kHz",
        "bitrate": 4800,
        "bitsync": True,
        "deviation": 5000,
        "dio0_pin": {"number": 10},
        "frequency": 915000000,
        "modulation": "FSK",
        "pa_pin": "BOOST",
        "pa_power": 13,
        "packet_mode": True,
        "payload_length": 0,
        "preamble_size": 4,
        "rx_start": True,
        "shaping": "NONE",
        "sync_value": [0x2D, 0xD4],
        **options,
    }


def _without(key: str, **options: Any) -> ConfigType:
    config = _radio(**options)
    del config[key]
    return config


def _full_config(radio: ConfigType, **bus_pins: int) -> Config:
    """A full config carrying one SPI bus and one radio, as the ID pass leaves it."""
    bus: ConfigType = {CONF_ID: ID(BUS_ID, is_declaration=True, type="spi"), **bus_pins}
    full = Config()
    full["spi"] = [bus]
    full["sx1231"] = [radio]
    full.declare_ids.append((bus[CONF_ID], ["spi", 0, CONF_ID]))
    full.declare_ids.append((radio[CONF_ID], ["sx1231", 0, CONF_ID]))
    return full


@pytest.fixture(autouse=True)
def esp32(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)


@pytest.mark.parametrize(
    "config",
    [
        _radio(),
        _radio(modulation="OOK", shaping="CUTOFF_BR_X_2"),
        _radio(shaping="GAUSSIAN_BT_0_5", bandwidth="500_0kHz"),
        _radio(pa_pin="RFO", pa_power=13),
        _radio(pa_pin="BOOST", pa_power=-2),
        # GPIO16 can be DIO0 on chips other than the ESP8266
        _radio(dio0_pin={"number": 16}),
        # Continuous mode needs no DIO0 or bit synchronizer and sends no packets to time
        _without("dio0_pin", packet_mode=False, bitsync=False, preamble_size=65535),
        # The largest packet takes exactly the 3200 ms limit: (1851 + 2 + 1 + 64 + 2) bytes at 4800 bps
        _radio(preamble_size=1851),
        # A fixed length is timed instead of the largest packet
        _radio(preamble_size=1905, payload_length=10),
        _radio(frequency=290000000),
        _radio(frequency=424000000),
        _radio(frequency=1020000000),
        _radio(deviation=600),
        # OOK has no deviation
        _radio(modulation="OOK", deviation=0, bitrate=32768),
        # The radio's divider of 129 gives 248062 bps, under twice the 125 kHz bandwidth
        _radio(bitrate=249027, deviation=50000),
    ],
)
def test_config_valid(config: ConfigType) -> None:
    assert sx1231.validate_config(config) is config


@pytest.mark.parametrize(
    ("config", "message"),
    [
        (
            _radio(modulation="OOK", bandwidth="500_0kHz"),
            "500_0kHz is not available with OOK",
        ),
        (
            _radio(modulation="OOK", shaping="GAUSSIAN_BT_0_5"),
            "GAUSSIAN_BT_0_5 is only available with FSK",
        ),
        (_radio(shaping="CUTOFF_BR_X_1"), "CUTOFF_BR_X_1 is only available with OOK"),
        (_without("dio0_pin"), "'dio0_pin' required in packet mode"),
        (_radio(bitsync=False), "'bitsync' cannot be turned off in packet mode"),
        (_radio(sync_value=[0x2D, 0x00]), "sync value byte of 0x00"),
        (_radio(pa_pin="RFO", pa_power=14), "PA power must be -18 to 13 dBm"),
        (_radio(pa_pin="BOOST", pa_power=-3), "PA power must be -2 to 20 dBm"),
        (_radio(preamble_size=1852), "takes 3202 ms to send, and the limit is 3200 ms"),
        (
            _radio(preamble_size=1906, payload_length=10),
            "a packet of 10 bytes takes 3202 ms",
        ),
        # 4000 ms at the requested bitrate, more at the one the radio's divider gives
        (_radio(bitrate=68000, preamble_size=33931), "takes 4000 ms to send"),
        (_radio(frequency=340000001), "only covers 290 to 340 MHz, 424 to 510 MHz"),
        (_radio(frequency=600000000), "only covers 290 to 340 MHz"),
        (_radio(deviation=599), "at least 600 Hz with FSK"),
        (_radio(modulation="OOK", bitrate=32769), "above 32768 with OOK"),
        (_radio(bitrate=250000), "below 250000, twice the 'bandwidth'"),
        # The radio's divider of 128 gives 250000 bps
        (_radio(bitrate=249028), "nearest bitrate is 250000, which must be below"),
        (
            _radio(modulation="OOK", bitrate=5300, bandwidth="2_6kHz"),
            "below 5208, twice the 'bandwidth'",
        ),
    ],
)
def test_config_invalid(config: ConfigType, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        sx1231.validate_config(config)


@pytest.mark.parametrize(
    ("data", "expected"),
    [
        ("hi", b"hi"),
        ([0x01, 0xFF], [0x01, 0xFF]),
        ([0] * 64, [0] * 64),
        ("", None),
        ([], None),
        ([0] * 65, None),
        (5, None),
    ],
)
def test_packet_data(data: Any, expected: bytes | list[int] | None) -> None:
    if expected is None:
        with pytest.raises(cv.Invalid):
            sx1231.validate_packet_data(data)
    else:
        assert sx1231.validate_packet_data(data) == expected


def test_packet_data_schema_is_extractable() -> None:
    assert sx1231.validate_raw_data(SCHEMA_EXTRACT)([0x01]) == [0x01]


@pytest.mark.parametrize(
    ("dio0", "packet_mode", "message"),
    [
        (15, True, None),
        (16, False, None),
        (16, True, "GPIO16 has no interrupt"),
    ],
)
def test_esp8266_gpio16_rejected_as_dio0(
    set_core_config: SetCoreConfigCallable,
    dio0: int,
    packet_mode: bool,
    message: str | None,
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    radio = _radio(dio0_pin={"number": dio0}, packet_mode=packet_mode)
    if message is None:
        sx1231.validate_config(radio)
        return
    with pytest.raises(cv.Invalid, match=message):
        sx1231.validate_config(radio)


@pytest.mark.parametrize(
    ("bus_pins", "message"),
    [
        ({CONF_MISO_PIN: 12, CONF_MOSI_PIN: 13}, None),
        ({CONF_MOSI_PIN: 13}, "requires this spi bus to declare a miso_pin"),
        ({CONF_MISO_PIN: 12}, "requires this spi bus to declare a mosi_pin"),
    ],
)
def test_spi_bus_pins(
    set_core_config: SetCoreConfigCallable,
    bus_pins: dict[str, int],
    message: str | None,
) -> None:
    radio = _radio()
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config=_full_config(radio, **bus_pins)
    )
    if message is None:
        sx1231.FINAL_VALIDATE_SCHEMA(radio)
        return
    with pytest.raises(cv.Invalid, match=message):
        sx1231.FINAL_VALIDATE_SCHEMA(radio)


def _check(
    validator: Callable[[ConfigType], None],
    config: ConfigType,
    message: str | None,
) -> None:
    """Assert that the validator accepts the config unchanged, or rejects it with the message."""
    if message is None:
        unchanged = copy.deepcopy(config)
        validator(config)
        assert config == unchanged
        return
    with pytest.raises(cv.Invalid, match=message):
        validator(config)


def _transport(providers: list[ConfigType]) -> ConfigType:
    return {
        CONF_ID: ID(TRANSPORT_ID, is_declaration=True, type="transport"),
        "sx1231_id": ID(RADIO_ID, is_declaration=False, type="sx1231"),
        "providers": providers,
    }


@pytest.mark.parametrize(
    ("radio", "providers", "message"),
    [
        (_radio(), [], None),
        (_radio(), PROVIDERS, None),
        # A transport with no providers only sends, so the radio may sleep between packets
        (_radio(rx_start=False), [], None),
        (_radio(packet_mode=False), [], "'packet_mode' must be true"),
        (_radio(payload_length=16), [], "'payload_length' must be 0"),
        (_radio(rx_start=False), PROVIDERS, "unless its 'rx_start' is true"),
        (_radio(sync_value=[]), [], "The radio needs a 'sync_value'"),
    ],
)
def test_packet_transport_final_validate(
    set_core_config: SetCoreConfigCallable,
    radio: ConfigType,
    providers: list[ConfigType],
    message: str | None,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(radio))
    config = _transport(providers)
    _check(packet_transport.FINAL_VALIDATE_SCHEMA, config, message)


@pytest.mark.parametrize(
    ("sensor_transport", "message"),
    [
        (TRANSPORT_ID, "unless its 'rx_start' is true"),
        ("other_transport", None),
    ],
)
def test_packet_transport_provider_named_by_sensor(
    set_core_config: SetCoreConfigCallable,
    sensor_transport: str,
    message: str | None,
) -> None:
    """A provider that only a remote sensor names needs the receiver too."""
    radio = _radio(rx_start=False)
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(radio))
    validate_packet_transport_sensor(
        {
            "transport_id": ID(sensor_transport, is_declaration=False),
            "provider": "other-device",
            "remote_id": "temperature",
        }
    )
    config = _transport([])
    _check(packet_transport.FINAL_VALIDATE_SCHEMA, config, message)


@pytest.mark.parametrize(
    ("radio", "message"),
    [
        (_radio(), None),
        # No layer on the link needs packets back, so the radio may sleep between packets
        (_radio(rx_start=False), None),
        (_radio(packet_mode=False), "'packet_mode' must be true"),
        (_radio(sync_value=[]), "The radio needs a 'sync_value'"),
        (_radio(payload_length=16), "'payload_length' must be 0"),
    ],
)
def test_packet_interface_final_validate(
    set_core_config: SetCoreConfigCallable,
    radio: ConfigType,
    message: str | None,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=_full_config(radio))
    config: ConfigType = {
        "sx1231_id": ID(RADIO_ID, is_declaration=False, type="sx1231"),
        "max_packet_size": 64,
    }
    _check(packet_interface.FINAL_VALIDATE_SCHEMA, config, message)
