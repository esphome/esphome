"""Tests for reserving the tap of a serial proxy."""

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
