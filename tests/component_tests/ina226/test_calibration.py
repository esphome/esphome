"""The ina226 current LSB and calibration are worked out in codegen as setup() did."""

from __future__ import annotations

from collections.abc import Callable
from ctypes import c_float
import math
from pathlib import Path
import re

import pytest

from esphome.components.ina226.sensor import CONFIG_SCHEMA
import esphome.config_validation as cv

# id: (max current A, shunt ohm), as in test_calibration.yaml
CASES = {
    "ina_default": (3.2, 0.1),
    # float32 gives 31999 here, double math 32000
    "ina_float_rounding": (2.6, 0.002),
    "ina_high_current": (20.0, 0.002),
}


def _f(value: float) -> float:
    return c_float(value).value


def _reference(max_current_a: float, shunt_resistance_ohm: float) -> tuple[int, int]:
    """Line for line the float math the C++ setup() did before."""
    lsb = math.ceil(_f(_f(_f(max_current_a) * _f(1000000.0)) / _f(32768)))
    product = _f(_f(lsb) * _f(shunt_resistance_ohm))
    calibration = int(_f(_f(0.00512) / _f(product / _f(1000000.0))))
    return lsb, calibration & 0xFFFF


def test_ina226_calibration(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/ina226/test_calibration.yaml")
    for id_, case in CASES.items():
        match = re.search(rf"new\({id_}\) ina226::INA226Component\(([^)]*)\)", main_cpp)
        assert match, id_
        args = tuple(int(arg) for arg in match.group(1).split(","))
        assert args == _reference(*case), id_
    assert "ina_float_rounding) ina226::INA226Component(80, 31999)" in main_cpp


def test_zero_shunt_resistance_is_rejected() -> None:
    """The calibration divides by the shunt resistance, so zero is a configuration error."""
    with pytest.raises(cv.MultipleInvalid) as exc:
        CONFIG_SCHEMA({"shunt_resistance": "0 ohm"})
    assert ["shunt_resistance"] in [error.path for error in exc.value.errors]
