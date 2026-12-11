"""The ina226 current LSB and calibration are worked out in codegen as setup() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome.components.ina226.sensor import CONFIG_SCHEMA, _validate_calibration
import esphome.config_validation as cv

# id: (current LSB uA, CALIBRATION) that the old C++ float32 setup() wrote
CASES = {
    "ina_default": (98, 522),
    # float32 gives 31999 here, double math 32000
    "ina_float_rounding": (80, 31999),
    "ina_high_current": (611, 4189),
}


def test_ina226_calibration(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/ina226/test_calibration.yaml")
    for id_, expected in CASES.items():
        match = re.search(rf"new\({id_}\) ina226::INA226Component\(([^)]*)\)", main_cpp)
        assert match, id_
        assert tuple(int(arg) for arg in match.group(1).split(",")) == expected, id_


def test_zero_shunt_resistance_is_rejected() -> None:
    """The calibration divides by the shunt resistance, so zero is a configuration error."""
    with pytest.raises(cv.MultipleInvalid) as exc:
        CONFIG_SCHEMA({"shunt_resistance": "0 ohm"})
    assert ["shunt_resistance"] in [error.path for error in exc.value.errors]


@pytest.mark.parametrize(
    ("shunt", "max_current", "fix"),
    [
        (0.0001, 3.2, "raise"),  # 522449 would wrap to a wrong register value
        (1e-50, 3.2, "raise"),  # shunt underflows float32
        (0.1, 1e40, "lower"),  # max current overflows float32
        (100.0, 3.2, "lower"),  # rounds down to 0
    ],
)
def test_calibration_out_of_range_is_rejected(
    shunt: float, max_current: float, fix: str
) -> None:
    with pytest.raises(cv.Invalid) as exc:
        _validate_calibration({"shunt_resistance": shunt, "max_current": max_current})
    assert exc.value.path == ["shunt_resistance"]
    assert f"{fix} 'max_current'" in str(exc.value)


def test_calibration_in_range_is_accepted() -> None:
    config = {"shunt_resistance": 0.1, "max_current": 3.2}
    assert _validate_calibration(config) is config


def test_current_lsb_beyond_uint32_is_rejected() -> None:
    # A tiny shunt keeps the calibration in range, so only the LSB check catches it
    with pytest.raises(cv.Invalid) as exc:
        _validate_calibration({"shunt_resistance": 1e-9, "max_current": 2e8})
    assert exc.value.path == ["max_current"]
