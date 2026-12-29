"""Tests for the udp component configuration schema."""

from __future__ import annotations

import pytest

from esphome.components import udp
from esphome.components.packet_transport import (
    CONF_BINARY_SENSORS,
    CONF_ENCRYPTION,
    CONF_PING_PONG_ENABLE,
    CONF_PROVIDERS,
    CONF_ROLLING_CODE_ENABLE,
    CONF_SENSORS,
)
import esphome.config_validation as cv


@pytest.mark.parametrize(
    "option",
    [
        CONF_PROVIDERS,
        CONF_ENCRYPTION,
        CONF_PING_PONG_ENABLE,
        CONF_ROLLING_CODE_ENABLE,
        CONF_SENSORS,
        CONF_BINARY_SENSORS,
    ],
)
def test_relocated_option_rejected(option: str) -> None:
    """Options that moved to packet_transport raise a pointing error."""
    with pytest.raises(cv.Invalid) as exc_info:
        udp.CONFIG_SCHEMA({option: True})
    assert (
        f"The '{option}' option should now be configured in the 'packet_transport' component"
        in str(exc_info.value)
    )


@pytest.mark.parametrize("size", [508, 1472])
def test_max_packet_size_accepted(size: int) -> None:
    """max_packet_size accepts the default up to the largest unfragmented IPv4 payload."""
    assert udp.CONFIG_SCHEMA({"max_packet_size": size})["max_packet_size"] == size


@pytest.mark.parametrize("size", [507, 1473])
def test_max_packet_size_out_of_range_rejected(size: int) -> None:
    """max_packet_size outside 508 to 1472 is refused."""
    with pytest.raises(cv.Invalid):
        udp.CONFIG_SCHEMA({"max_packet_size": size})
