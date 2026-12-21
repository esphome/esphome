"""Tests for the ntc calibration validation."""

from math import log

import pytest

from esphome import config_validation as cv
from esphome.components.const import CONF_B_CONSTANT
from esphome.components.ntc.sensor import CONF_A, CONF_B, CONF_C, process_calibration
from esphome.const import CONF_REFERENCE_RESISTANCE, CONF_REFERENCE_TEMPERATURE


def _b_constant(beta: object, temperature: object = 25, resistance: object = "10kΩ"):
    return {
        CONF_B_CONSTANT: beta,
        CONF_REFERENCE_TEMPERATURE: temperature,
        CONF_REFERENCE_RESISTANCE: resistance,
    }


def test_accepts_b_constant_calibration() -> None:
    result = process_calibration(_b_constant(3950))
    assert result[CONF_A] == pytest.approx(1 / (25 + 273.15) - log(10000.0) / 3950)
    assert result[CONF_B] == pytest.approx(1 / 3950)
    assert result[CONF_C] == 0


@pytest.mark.parametrize(
    "beta",
    [
        0,
        -3950,
    ],
)
def test_rejects_a_non_positive_b_constant(beta: float) -> None:
    with pytest.raises(cv.Invalid):
        process_calibration(_b_constant(beta))


@pytest.mark.parametrize(
    "temperature",
    [
        -273.15,
        -300,
    ],
)
def test_rejects_an_absolute_zero_reference_temperature(temperature: float) -> None:
    with pytest.raises(cv.Invalid):
        process_calibration(_b_constant(3950, temperature=temperature))


@pytest.mark.parametrize(
    "resistance",
    [
        "0Ω",
        "-1kΩ",
    ],
)
def test_rejects_a_non_positive_reference_resistance(resistance: str) -> None:
    with pytest.raises(cv.Invalid):
        process_calibration(_b_constant(3950, resistance=resistance))


@pytest.mark.parametrize(
    "points",
    [
        ["1000 -> 25°C", "1000 -> 30°C", "2000 -> 85°C"],
        ["0 -> 25°C", "1000 -> 50°C", "2000 -> 85°C"],
        ["-1000 -> 25°C", "1000 -> 50°C", "2000 -> 85°C"],
    ],
)
def test_rejects_degenerate_steinhart_points(points: list[str]) -> None:
    with pytest.raises(cv.Invalid, match="positive, distinct resistances"):
        process_calibration(points)


def test_accepts_steinhart_calibration() -> None:
    result = process_calibration(["2750 -> 25°C", "1000 -> 85°C", "330 -> 150°C"])
    assert set(result) == {CONF_A, CONF_B, CONF_C}
    assert all(isinstance(result[key], float) for key in result)
