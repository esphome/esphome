"""The QMC5883L CONTROL_1 byte and scale are worked out in codegen as setup() and read_sensor_() did."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

# id: (µT per LSB, CONTROL_1), for the options in test_qmc5883l.yaml
EXPECTED = {
    "qmc_default": (0.00833, 0x0D),  # 200 Hz, 200 µT, 512x
    "qmc_wide": (0.0333, 0xD1),  # 10 Hz, 800 µT, 64x
    "qmc_mixed": (0.00833, 0x49),  # 100 Hz, 200 µT, 256x
    "qmc_other": (0.0333, 0x95),  # 50 Hz, 800 µT, 128x
}


def test_qmc5883l_registers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/qmc5883l/test_qmc5883l.yaml")
    for id_, expected in EXPECTED.items():
        match = re.search(
            rf"new\({id_}\) qmc5883l::QMC5883LComponent\(([^)]*)\)", main_cpp
        )
        assert match, id_
        args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
        assert args == pytest.approx(expected, rel=1e-6), id_
