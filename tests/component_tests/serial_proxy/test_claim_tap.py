"""Tests for reserving the tap of a serial proxy."""

from collections.abc import Callable

import pytest

from esphome.components import serial_proxy
import esphome.config_validation as cv
from esphome.core import ID


@pytest.mark.parametrize(
    "claims",
    [
        [("p0", "tap_a a0")],
        [("p0", "tap_a a0"), ("p0", "tap_a a0")],
        [("p0", "tap_a a0"), ("p1", "tap_b b0")],
    ],
    ids=["one_tap", "same_tap_validated_twice", "one_tap_per_proxy"],
)
def test_claim_tap_accepted(claims: list[tuple[str, str]]) -> None:
    for proxy_id, user in claims:
        serial_proxy.claim_tap(ID(proxy_id), user)


def test_second_tap_on_a_proxy_is_refused() -> None:
    serial_proxy.claim_tap(ID("p0"), "tap_a a0")
    with pytest.raises(
        cv.Invalid, match="serial_proxy p0 is tapped by both 'tap_a a0' and 'tap_b b0'"
    ):
        serial_proxy.claim_tap(ID("p0"), "tap_b b0")


PROXY_YAML = """
wifi:
  ssid: x
  password: password1
api:
uart:
  - id: uart_bus
    rx_pin: GPIO3
    tx_pin: GPIO1
    baud_rate: 115200
serial_proxy:
  - id: ezsp_serial
    name: Zigbee
    port_type: TTL
    uart_id: uart_bus
"""


@pytest.mark.parametrize(
    ("tap", "expected"),
    [("", False), ("ezsp_proxy_tap:\n  serial_proxy_id: ezsp_serial\n", True)],
    ids=["no_tap", "tap"],
)
def test_tap_interface_is_compiled_only_for_a_tap(
    generate_defines: Callable[[str], set[str]], tap: str, expected: bool
) -> None:
    assert ("USE_SERIAL_PROXY_TAP" in generate_defines(PROXY_YAML + tap)) is expected
