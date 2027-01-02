"""Schema checks for raw codes."""

import pytest

from esphome.components.remote_base import RAW_SCHEMA
import esphome.config_validation as cv


@pytest.mark.parametrize(
    ("code", "micros"),
    [
        ([1000, -500], [1000, -500]),
        (["1ms", "-500us"], [1000, -500]),
        ([1000, "-0.5ms", "250us"], [1000, -500, 250]),
    ],
)
def test_code_accepts_numbers_and_time_units(
    code: list[int | str], micros: list[int]
) -> None:
    validated = RAW_SCHEMA({"code": code})["code"]
    assert [getattr(v, "total_microseconds", v) for v in validated] == micros


@pytest.mark.parametrize("code", [[1000, 500], ["1ms", "500us"], ["-1ms", -500]])
def test_code_must_alternate(code: list[int | str]) -> None:
    with pytest.raises(cv.Invalid, match="must alternate"):
        RAW_SCHEMA({"code": code})
