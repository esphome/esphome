"""The QMC5883L CONTROL_1 byte and scale are worked out in codegen as setup() and read_sensor_() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

# The old C++ enum values
DATARATE = {10: 0b00, 50: 0b01, 100: 0b10, 200: 0b11}
RANGE = {200: 0b00, 800: 0b01}
OVERSAMPLING = {512: 0b00, 256: 0b01, 128: 0b10, 64: 0b11}
# The old read_sensor_() switch, mG per LSB for each range
MG_PER_BIT = {200: 0.0833, 800: 0.333}

# id: (data rate, range, oversampling), as in test_qmc5883l.yaml
CASES = {
    "qmc_default": (200, 200, 512),
    "qmc_wide": (10, 800, 64),
    "qmc_mixed": (100, 200, 256),
    "qmc_other": (50, 800, 128),
}


def _reference(datarate: int, range_: int, oversampling: int) -> list[float]:
    """µT per LSB and the CONTROL_1 byte as the C++ code assembled them before."""
    control_1 = 0
    control_1 |= 0b01 << 0
    control_1 |= DATARATE[datarate] << 2
    control_1 |= RANGE[range_] << 4
    control_1 |= OVERSAMPLING[oversampling] << 6
    return [MG_PER_BIT[range_] * 0.1, control_1]


def test_qmc5883l_registers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/qmc5883l/test_qmc5883l.yaml")
    for id_, case in CASES.items():
        match = re.search(
            rf"new\({id_}\) qmc5883l::QMC5883LComponent\(([^)]*)\)", main_cpp
        )
        assert match, id_
        args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
        assert args == pytest.approx(_reference(*case), rel=1e-6), id_
