"""The HLW8032 current multiplier is worked out in codegen."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest


def test_hlw8032_multipliers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/hlw8032/test_hlw8032.yaml")
    match = re.search(
        r"new\(hlw8032_meter\) hlw8032::HLW8032Component\(([^)]*)\)", main_cpp
    )
    assert match, main_cpp
    args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
    # The voltage divider, then 1 / (the current resistor in mΩ)
    assert args == pytest.approx([1.72, 1 / 2.0], rel=1e-6)
