"""The ina226 current LSB and calibration are worked out in codegen as setup() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome.components.ina226.sensor import CONFIG_SCHEMA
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
