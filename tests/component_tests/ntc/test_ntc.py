"""Calibration of the ntc sensor."""

import pytest

from esphome.components.ntc.sensor import CONFIG_SCHEMA
import esphome.config_validation as cv
from esphome.types import ConfigType

B_CONSTANT = {
    "b_constant": 3950,
    "reference_resistance": "10k",
    "reference_temperature": "25°C",
}


def _calibration(calibration: ConfigType | list[str]) -> ConfigType:
    config = {"name": "NTC", "sensor": "resistance", "calibration": calibration}
    return CONFIG_SCHEMA(config)["calibration"]


@pytest.mark.parametrize(
    ("calibration", "a", "b", "c"),
    [
        (B_CONSTANT, 1.02228469e-3, 2.53164557e-4, 0),
        (
            ["10.0kOhm -> 25°C", "27.219kOhm -> 0°C", "14.674kOhm -> 15°C"],
            8.40791949e-4,
            2.58456534e-4,
            1.69907864e-7,
        ),
        ({"a": 1e-3, "b": 2e-4, "c": 3e-7}, 1e-3, 2e-4, 3e-7),
    ],
)
def test_coefficients(
    calibration: ConfigType | list[str], a: float, b: float, c: float
) -> None:
    """Each form of calibration gives the Steinhart-Hart coefficients."""
    assert _calibration(calibration) == pytest.approx({"a": a, "b": b, "c": c})


@pytest.mark.parametrize(
    ("key", "value", "lowest"),
    [
        ("b_constant", 0, "0"),
        ("reference_resistance", 0, "0"),
        ("reference_temperature", "-273.15°C", "-273.15"),
    ],
)
def test_zero_is_rejected(key: str, value: float | str, lowest: str) -> None:
    """These are divided by or go into a logarithm, so zero has no coefficients."""
    with pytest.raises(cv.Invalid, match=f"higher than {lowest}"):
        _calibration({**B_CONSTANT, key: value})
