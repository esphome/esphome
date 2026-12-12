"""The HMC5883L register bytes and scale are worked out in codegen as setup() and update() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

# id: (µT per LSB, CONFIG_A, CONFIG_B), for the options in test_hmc5883l.yaml
EXPECTED = {
    "hmc_default": (0.092, 0x00, 0x20),  # 1x, 0.75 Hz, 130 µT
    "hmc_fast": (0.073, 0x70, 0x00),  # 8x, 15 Hz, 88 µT
    "hmc_slow": (0.435, 0x20, 0xE0),  # 2x, 0.75 Hz, 810 µT
    "hmc_mid": (0.227, 0x54, 0x80),  # 4x, 30 Hz, 400 µT
}


def test_hmc5883l_registers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/hmc5883l/test_hmc5883l.yaml")
    for id_, expected in EXPECTED.items():
        match = re.search(
            rf"new\({id_}\) hmc5883l::HMC5883LComponent\(([^)]*)\)", main_cpp
        )
        assert match, id_
        args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
        assert args == pytest.approx(expected, rel=1e-6), id_
