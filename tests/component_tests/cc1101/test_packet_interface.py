"""Tests for the cc1101 packet interface's final validation and airtime."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components.cc1101 import packet_interface
from esphome.components.packet_interface.radio_link import packet_airtime_ms
from esphome.config import Config
import esphome.config_validation as cv
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.fixture(autouse=True)
def esp32(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)


def _radio(**options: Any) -> ConfigType:
    """The settings of a radio that a link reads, as the schema leaves them."""
    return {
        CONF_ID: ID("radio", is_declaration=True, type="cc1101"),
        "packet_mode": True,
        "packet_length": 0,
        "modulation_type": "GFSK",
        "symbol_rate": 38400,
        "manchester": False,
        "num_preamble": 2,
        "sync_mode": "16/16",
        "sync1": 0xD3,
        "sync0": 0x91,
        **options,
    }


def _validate(radio: ConfigType, **options: Any) -> None:
    full = Config()
    full["cc1101"] = [radio]
    full.declare_ids.append((radio[CONF_ID], ["cc1101", 0, CONF_ID]))
    token = fv.full_config.set(full)
    try:
        packet_interface.FINAL_VALIDATE_SCHEMA(
            packet_interface.CONFIG_SCHEMA({"cc1101_id": "radio", **options})
            | {"cc1101_id": ID("radio", is_declaration=False, type="cc1101")}
        )
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize(
    "radio",
    [{}, {"sync_mode": "30/32"}, {"symbol_rate": 600}],
)
def test_radio_valid(radio: dict[str, Any]) -> None:
    """Packets of varying length with a sync word are accepted, at any speed."""
    _validate(_radio(**radio))


@pytest.mark.parametrize(
    ("radio", "message"),
    [
        ({"packet_mode": False}, "'packet_mode' must be true"),
        ({"packet_length": 8}, "'packet_length' must be 0"),
        ({"sync_mode": "None"}, "needs a 'sync_mode'"),
    ],
)
def test_radio_invalid(radio: dict[str, Any], message: str) -> None:
    """A link cannot use a radio that sends no packets, only fixed ones, or cannot tell when one arrives."""
    with pytest.raises(cv.Invalid, match=message):
        _validate(_radio(**radio))


def test_radio_without_packet_mode() -> None:
    """A radio for remote_transmitter has no packet_length."""
    radio = _radio(packet_mode=False)
    del radio["packet_length"]
    with pytest.raises(cv.Invalid, match="'packet_mode' must be true"):
        _validate(radio)


def test_reliability_timeout_needs_the_airtime() -> None:
    """Too short only at the speed of this radio."""
    reliability = {"timeout": "1s", "ack_delay": "100ms"}
    _validate(_radio(), reliability=reliability)
    with pytest.raises(cv.Invalid, match="timeout"):
        _validate(_radio(symbol_rate=600), reliability=reliability)


def test_link_gets_the_airtime(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The longest packet takes 2.5 s with these settings."""
    main_cpp = generate_main(component_config_path("packet_interface.yaml"))
    assert "set_max_busy(3134)" in main_cpp


def test_max_packet_size() -> None:
    """The length byte takes one of the 64 bytes in the FIFO."""
    config = packet_interface.CONFIG_SCHEMA({"cc1101_id": "radio"})
    assert config["max_packet_size"] == 63
    with pytest.raises(cv.Invalid):
        packet_interface.CONFIG_SCHEMA({"cc1101_id": "radio", "max_packet_size": 64})


@pytest.mark.parametrize(
    ("radio", "bits_sent", "bitrate"),
    [
        # Preamble, sync word, length byte, 10 bytes and CRC
        ({}, (4 + 2 + 1 + 10 + 2) * 8, 38400),
        ({"num_preamble": 7}, (24 + 2 + 1 + 10 + 2) * 8, 38400),
        ({"sync_mode": "30/32"}, (4 + 4 + 1 + 10 + 2) * 8, 38400),
        # The preamble and the sync word are sent as 2-FSK
        ({"modulation_type": "4-FSK"}, (2 * (4 + 2) + 1 + 10 + 2) * 8, 76800),
        ({"manchester": True}, (4 + 2 + 1 + 10 + 2) * 8, 19200),
    ],
)
def test_airtime(radio: dict[str, Any], bits_sent: int, bitrate: int) -> None:
    """The airtime follows from the radio's own settings."""
    settings = packet_interface._airtime_settings(_radio(**radio))
    assert packet_airtime_ms(settings, 10) == pytest.approx(bits_sent / bitrate * 1000)
