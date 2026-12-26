"""Tests for the knx component's validators."""

from typing import Any

import pytest

from esphome.components.knx import dpt, group_address, group_addresses
import esphome.config_validation as cv


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        (9, "DPT_9"),
        ("9.001", "DPT_9"),
        (9.001, "DPT_9"),
        ("5.001", "DPT_5_001"),
        ("5.003", "DPT_5_003"),
        ("5.010", "DPT_5"),
        ("20.102", "DPT_20"),
        ("12.1200", "DPT_12"),
        ("20.1000", "DPT_20"),
        ("8.001", "DPT_8"),
        ("13.010", "DPT_13"),
    ],
)
def test_dpt(value: Any, expected: str) -> None:
    assert dpt(value) == expected


@pytest.mark.parametrize(
    "value",
    [
        5.01,  # what YAML makes of an unquoted 5.010; must not become 5.001
        5.1,
        "5.1",
        "4",
        "9.0010",
        12.12,  # an unquoted 12.1200
        "12.12000",
        "temperature",
        # Scaled sub numbers without a codec; the raw count would be sent as the value
        "7.003",
        "7.004",
        "8.003",
        "8.004",
        "8.010",
        "13.002",
    ],
)
def test_dpt_invalid(value: Any) -> None:
    with pytest.raises(cv.Invalid):
        dpt(value)


def test_group_address() -> None:
    assert group_address("1/2/3") == 0x0A03
    assert group_address("31/7/255") == 0xFFFF
    for value in ("0/0/0", "32/0/1", "1/8/1", "1/2/256", "1/2", "1.2.3"):
        with pytest.raises(cv.Invalid):
            group_address(value)


def test_group_addresses() -> None:
    assert group_addresses("1/2/3") == [0x0A03]
    assert group_addresses(["1/2/3", "1/2/4"]) == [0x0A03, 0x0A04]
    for value in ([], ["1/2/3", "1/2/3"]):
        with pytest.raises(cv.Invalid):
            group_addresses(value)
