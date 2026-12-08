"""The HLW8012 and HLW8032 multipliers are worked out in codegen with the formulas setup() used."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

CLOCK = 3579000


def _ctor_args(main_cpp: str, id_: str, cls: str) -> list[float]:
    match = re.search(rf"new\({id_}\) {cls}\(([^)]*)\)", main_cpp)
    assert match, main_cpp
    return [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]


def _hlw8012_reference(model: str, resistor: float, divider: float) -> list[float]:
    """Power, current and voltage multipliers as the C++ setup() computed them before."""
    if model == "BL0937":
        ref = 1.218
        return [
            ref * ref * divider / resistor / 1721506.0,
            ref / resistor / 94638.0,
            ref * divider / 15397.0,
        ]
    ref = 2.43
    return [
        ref * ref * divider / resistor * 64.0 / 24.0 / CLOCK,
        ref / resistor * 512.0 / 24.0 / CLOCK,
        ref * divider * 256.0 / CLOCK,
    ]


@pytest.mark.parametrize(
    ("id_", "model", "resistor", "divider"),
    [
        ("hlw_default", "HLW8012", 0.001, 2351),
        ("hlw_cse7759", "CSE7759", 0.002, 2000),
        ("hlw_bl0937", "BL0937", 0.001, 1600),
    ],
)
def test_hlw8012_multipliers(
    generate_main: Callable[[str | Path], str],
    id_: str,
    model: str,
    resistor: float,
    divider: float,
) -> None:
    main_cpp = generate_main("tests/component_tests/hlw8012/test_hlw8012.yaml")
    args = _ctor_args(main_cpp, id_, "hlw8012::HLW8012Component")
    assert args == pytest.approx(_hlw8012_reference(model, resistor, divider), rel=1e-6)


def test_hlw8032_multipliers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/hlw8012/test_hlw8012.yaml")
    # voltage divider, then 1 / (current resistor in mΩ)
    assert _ctor_args(
        main_cpp, "hlw8032_meter", "hlw8032::HLW8032Component"
    ) == pytest.approx([1.72, 1 / 2.0], rel=1e-6)
