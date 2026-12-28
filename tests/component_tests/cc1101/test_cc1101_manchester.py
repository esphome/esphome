"""Tests for cc1101 manchester and modulation_type validation."""

import pytest

from esphome.components.cc1101 import MODULATION, _validate_manchester
import esphome.config_validation as cv

_modulation = cv.enum(MODULATION, upper=False)


@pytest.mark.parametrize(
    ("modulation", "manchester"),
    [
        ("2-FSK", True),
        ("GFSK", True),
        ("ASK/OOK", True),
        ("4-FSK", False),
        ("MSK", False),
    ],
)
def test_manchester_valid(modulation: str, manchester: bool) -> None:
    """Manchester is accepted where the CC1101 supports it; 4-FSK and MSK stay valid without it."""
    config = {"modulation_type": _modulation(modulation), "manchester": manchester}
    assert _validate_manchester(config) is config


@pytest.mark.parametrize("modulation", ["4-FSK", "MSK"])
def test_manchester_invalid(modulation: str) -> None:
    """Manchester is rejected with 4-FSK and MSK modulation."""
    config = {"modulation_type": _modulation(modulation), "manchester": True}
    with pytest.raises(
        cv.Invalid,
        match=f"manchester is not supported with modulation_type {modulation}",
    ):
        _validate_manchester(config)
