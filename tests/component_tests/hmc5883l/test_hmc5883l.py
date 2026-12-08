"""The HMC5883L register bytes and scale are worked out in codegen as setup() and update() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

# The old C++ enum values
OVERSAMPLING = {1: 0b000, 2: 0b001, 4: 0b010, 8: 0b011}
DATARATE = {
    0.75: 0b000,
    1.5: 0b001,
    3.0: 0b010,
    7.5: 0b011,
    15: 0b100,
    30: 0b101,
    75: 0b110,
}
RANGE = {
    88: 0b000,
    130: 0b001,
    190: 0b010,
    250: 0b011,
    400: 0b100,
    470: 0b101,
    560: 0b110,
    810: 0b111,
}
# The old update() switch, mG per LSB for each range
MG_PER_BIT = {
    88: 0.73,
    130: 0.92,
    190: 1.22,
    250: 1.52,
    400: 2.27,
    470: 2.56,
    560: 3.03,
    810: 4.35,
}

# id: (oversampling, data rate picked for the update interval, range), as in test_hmc5883l.yaml
CASES = {
    "hmc_default": (1, 0.75, 130),
    "hmc_fast": (8, 15, 88),
    "hmc_slow": (2, 0.75, 810),
    "hmc_mid": (4, 30, 400),
}


def _reference(oversampling: int, datarate: float, range_: int) -> list[float]:
    """µT per LSB and the CONFIG_A and CONFIG_B bytes as the C++ code assembled them before."""
    config_a = 0
    config_a |= OVERSAMPLING[oversampling] << 5
    config_a |= DATARATE[datarate] << 2
    config_b = RANGE[range_] << 5
    return [MG_PER_BIT[range_] * 0.1, config_a, config_b]


def test_hmc5883l_registers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/hmc5883l/test_hmc5883l.yaml")
    for id_, case in CASES.items():
        match = re.search(
            rf"new\({id_}\) hmc5883l::HMC5883LComponent\(([^)]*)\)", main_cpp
        )
        assert match, id_
        args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
        assert args == pytest.approx(_reference(*case), rel=1e-6), id_
