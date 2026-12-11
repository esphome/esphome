"""The HLW8012 multipliers are worked out in codegen with the formulas setup() used."""

from __future__ import annotations

from collections.abc import Callable
import importlib
from pathlib import Path
import re

import pytest

import esphome.config_validation as cv

CLOCK = 3579000
# id: (model, current resistor, voltage divider), as in test_hlw8012.yaml
CASES = {
    "hlw_default": ("HLW8012", 0.001, 2351),
    "hlw_cse7759": ("CSE7759", 0.002, 2000),
    "hlw_bl0937": ("BL0937", 0.001, 1600),
}


def _reference(model: str, resistor: float, divider: float) -> list[float]:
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


def test_hlw8012_multipliers(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/hlw8012/test_hlw8012.yaml")
    for id_, case in CASES.items():
        match = re.search(
            rf"new\({id_}\) hlw8012::HLW8012Component\(([^)]*)\)", main_cpp
        )
        assert match, id_
        args = [float(arg.strip().rstrip("f")) for arg in match.group(1).split(",")]
        assert args == pytest.approx(_reference(*case), rel=1e-6), id_


@pytest.mark.parametrize("platform", ["hlw8012", "hlw8032"])
def test_zero_current_resistor_is_rejected(platform: str) -> None:
    """The multipliers divide by the resistor, so zero is a configuration error, not a crash."""
    schema = importlib.import_module(
        f"esphome.components.{platform}.sensor"
    ).CONFIG_SCHEMA
    with pytest.raises(cv.MultipleInvalid) as exc:
        schema({"current_resistor": "0 ohm"})
    # Other errors (the missing pins) are expected; only the resistor's own error matters
    assert ["current_resistor"] in [error.path for error in exc.value.errors]
