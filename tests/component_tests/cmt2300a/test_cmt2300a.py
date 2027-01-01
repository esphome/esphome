"""Tests for the cmt2300a config validation and code generation."""

from collections.abc import Callable
from contextlib import nullcontext
from pathlib import Path
import re
from typing import Any

import pytest

from esphome.components import cmt2300a
from esphome.components.cmt2300a import registers
from esphome.components.esp32 import KEY_BOARD, KEY_VARIANT, VARIANT_ESP32
from esphome.components.esp8266 import gpio as esp8266_gpio  # noqa: F401  registers the pin schema
from esphome.config import read_config
import esphome.config_validation as cv
from esphome.const import PlatformFramework
from esphome.core import CORE, Lambda
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

MINIMAL = {
    "cs_pin": 4,
    "fifo_cs_pin": 5,
    "irq_pin": 19,
    "frequency": "868.3MHz",
    "sync_value": [0x2D, 0xD4],
}


DEFAULTS = {
    "bitrate": 4800,
    "crc_enable": False,
    "crystal_tolerance": 20,
    "data_rate": 1e6,
    "deviation": 5000,
    "payload_length": 0,
    "preamble_size": 4,
    "rx_start": True,
    "whitening": False,
}


@pytest.fixture(autouse=True)
def esp32(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32},
    )


def _validate(**options: Any) -> ConfigType:
    return cmt2300a.CONFIG_SCHEMA({**MINIMAL, **options})


def test_defaults() -> None:
    config = _validate()
    assert {key: config[key] for key in DEFAULTS} == DEFAULTS


@pytest.mark.parametrize(
    ("options", "power"),
    [
        ({}, 10),
        ({"frequency": "433.92MHz"}, None),
        ({"frequency": "315MHz"}, None),
        ({"preamble_size": 1900}, None),
        ({"preamble_size": 1900, "payload_length": 8}, 10),
    ],
)
def test_default_power(options: dict[str, Any], power: int | None) -> None:
    """Without a known default, or when packets take too long to send, the radio only receives."""
    assert _validate(**options).get("pa_power") == power


@pytest.mark.parametrize(
    ("crystal_tolerance", "warns"), [("20ppm", False), ("40ppm", True)]
)
def test_warns_where_the_receiver_cannot_follow(
    crystal_tolerance: str, warns: bool, caplog: pytest.LogCaptureFixture
) -> None:
    """On this frequency the receiver follows the other device by 26 kHz, or 29 ppm."""
    _validate(frequency="870.69MHz", crystal_tolerance=crystal_tolerance)
    assert ("can only follow" in caplog.text) == warns


def test_irq_pin_needs_an_interrupt(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP8266_ARDUINO, platform_data={KEY_BOARD: "d1_mini"}
    )
    _validate(irq_pin=12)
    with pytest.raises(cv.Invalid, match="GPIO16 has no interrupt"):
        _validate(irq_pin=16)


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"irq_pin": {"number": 19, "inverted": True}}, "cannot be inverted"),
        ({"frequency": "600MHz"}, "only covers"),
        ({"bitrate": 499}, "at least 500"),
        ({"bitrate": 250001}, "at most 250000"),
        ({"bitrate": 100000, "deviation": "20kHz"}, "25000 to 200000 Hz"),
        ({"bitrate": 1000, "deviation": "16kHz"}, "4000 to 15000 Hz"),
        ({"bitrate": 200000, "deviation": "160kHz"}, "50000 to 150000 Hz"),
        ({"crystal_tolerance": "2.4ppm"}, "at least 2.5"),
        ({"crystal_tolerance": "41ppm"}, "at most 40"),
        (
            {"bitrate": 200000, "deviation": "150kHz", "crystal_tolerance": "40ppm"},
            "wider than the receiver",
        ),
        ({"pa_power": "12dBm"}, "one of -10, 0, 5, 7, 10, 13, 14, 16, 17 dBm"),
        ({"frequency": "315MHz", "pa_power": "13dBm"}, "only receive"),
        ({"pa_power": "13dBm", "preamble_size": 1900}, "ms to send"),
        ({"payload_length": 64}, "at most 63"),
        ({"sync_value": []}, "at least 1"),
        ({"sync_value": [1] * 9}, "at most 8"),
        ({"preamble_size": 0}, "at least 1"),
        ({"preamble_size": 65536}, "at most 65535"),
        ({"data_rate": "8MHz"}, "at most 5 MHz"),
        ({"spi_mode": "MODE3"}, "only has one SPI mode"),
    ],
)
def test_refuses_what_the_radio_cannot_do(
    options: dict[str, Any], message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate(**options)


@pytest.mark.parametrize("data", [[], [0] * 64])
def test_refuses_an_empty_or_too_long_packet(data: list[int]) -> None:
    with pytest.raises(cv.Invalid, match="length of value"):
        cmt2300a.SEND_PACKET_ACTION_SCHEMA(data)


def _add_link(option: str = "") -> dict[str, str]:
    """The change that adds a packet_interface with this option."""
    link = f"packet_interface:\n  - platform: cmt2300a\n    {option}\n"
    return {"\ncmt2300a:": f"\n{link}\ncmt2300a:"}


@pytest.mark.parametrize(
    ("changes", "message"),
    [
        (
            {"868.3MHz": "433.92MHz", "pa_power: 14dBm": ""},
            "'cmt2300a.send_packet' needs 'pa_power'",
        ),
        ({"interface: software": ""}, "to use 'interface: software'"),
        (
            {"      - cmt2300a.set_mode_rx": "      - delay: 1s"},
            "the packet",
        ),
        (_add_link(), "'payload_length' must be 0"),
        (
            {
                **_add_link(),
                "868.3MHz": "433.92MHz",
                "pa_power: 14dBm": "",
                "payload_length: 8": "",
            },
            "'pa_power', as a link sends packets",
        ),
        (
            {
                **_add_link("reliability:"),
                "payload_length: 8": "",
            },
            "'rx_start' is true",
        ),
        (_add_link("max_packet_size: 64"), "at most 63"),
    ],
)
def test_refuses_what_does_not_fit_the_rest_of_the_config(
    changes: dict[str, str],
    message: str,
    tmp_path: Path,
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    text = component_config_path("all_options.yaml").read_text()
    for old, new in changes.items():
        text = text.replace(old, new)
    CORE.config_path = tmp_path / "test.yaml"
    CORE.config_path.write_text(text)
    assert read_config({}) is None
    assert message in capsys.readouterr().out


def test_only_the_radio_that_sends_needs_a_power() -> None:
    cmt2300a.SEND_PACKET_ACTION_SCHEMA({"id": "sender", "data": [1]})
    receiver = _validate(id="receiver", frequency="433.92MHz")
    assert cmt2300a._validate_senders(receiver) is receiver


@pytest.mark.parametrize(
    ("data", "fits"), [([1, 2], True), ([1, 2, 3], False), (Lambda("return {};"), True)]
)
def test_packets_need_the_fixed_length(data: list[int] | Lambda, fits: bool) -> None:
    cmt2300a.SEND_PACKET_ACTION_SCHEMA({"id": "radio", "data": data})
    config = _validate(id="radio", payload_length=2)
    with nullcontext() if fits else pytest.raises(cv.Invalid, match="3 bytes"):
        cmt2300a._validate_senders(config)


@pytest.fixture
def main_cpp(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> str:
    return generate_main(component_config_path("all_options.yaml"))


@pytest.mark.parametrize(
    ("use", "number"),
    [
        ("get_register_device().set_cs_pin(", 4),
        ("get_fifo_device().set_cs_pin(", 5),
        ("CMT2300A(radio_registers, ", 16),
    ],
)
def test_each_pin_has_its_use(main_cpp: str, use: str, number: int) -> None:
    pin = re.search(rf"{re.escape(use)}(\w+)\)", main_cpp)[1]
    assert f"{pin}->set_pin(::GPIO_NUM_{number})" in main_cpp


@pytest.mark.parametrize(
    "call",
    [
        "get_register_device().set_three_wire(true)",
        "get_fifo_device().set_three_wire(true)",
        "set_settings(868300000, 9600, 20000)",
        "set_payload_length(8)",
        "set_crc_enable(true)",
        "set_rx_start(false)",
        "set_pa_power(14)",
        "add_on_packet_callback(",
        "set_mode_rx()",
        "set_mode_standby()",
        "set_mode_sleep()",
    ],
)
def test_driver_gets_the_options(main_cpp: str, call: str) -> None:
    assert f"radio->{call}" in main_cpp


def test_on_packet_gets_its_variables_in_the_drivers_order(main_cpp: str) -> None:
    assert re.search(r"ByteView.*& x, .*float.*& rssi, .*float.*& snr\)", main_cpp)


def test_registers_get_the_options(main_cpp: str) -> None:
    table = re.search(
        r"radio_registers\[.*?\] PROGMEM = \{(.*?)\}", main_cpp, re.DOTALL
    )
    assert bytes(int(value, 0) for value in table[1].split(",")) == (
        registers.config_registers(
            frequency=868.3e6,
            bitrate=9600,
            deviation=20e3,
            tolerance_ppm=10,
            preamble_size=5,
            sync_value=[0x2D, 0xD4],
            payload_length=8,
            crc=True,
            whitening=True,
            power=14,
        )
    )
