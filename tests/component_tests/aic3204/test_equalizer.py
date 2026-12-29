"""Tests for the validation, coefficients and code generation of the aic3204 equalizer."""

import cmath
from collections.abc import Callable
import math
from pathlib import Path
from typing import Any

import pytest

from esphome.components.aic3204.audio_dac import (
    CONFIG_SCHEMA,
    EQUALIZER_SCHEMA,
    _filter_coefficients,
)
import esphome.config_validation as cv
from esphome.core import CORE, EsphomeError

FILTER = {"frequency": "5700Hz", "gain": "-12dB", "q": 2}


def _decode(data: list[int]) -> tuple[float, ...]:
    """N0, N1, N2, D1 and D2 as the chip reads them, as a part of full scale."""
    return tuple(
        int.from_bytes(data[i : i + 3], "big", signed=True) / (1 << 23)
        for i in range(0, 20, 4)
    )


def _response_db(data: list[int], sample_rate: int, frequency: float) -> float:
    n0, n1, n2, d1, d2 = _decode(data)
    z1 = cmath.exp(-2j * math.pi * frequency / sample_rate)
    response = (n0 + 2 * n1 * z1 + n2 * z1**2) / (1 - 2 * d1 * z1 - d2 * z1**2)
    return 20 * math.log10(abs(response))


def test_response() -> None:
    data = _filter_coefficients(48000, 5700, -12, 2)
    assert _response_db(data, 48000, 5700) == pytest.approx(-12, abs=0.01)
    assert _response_db(data, 48000, 1000) == pytest.approx(0, abs=0.3)
    assert _response_db(data, 48000, 20) == pytest.approx(0, abs=0.01)


def test_zero_gain_is_flat() -> None:
    """N0 is 1.0 here, which is stored as the largest value, like the reset value."""
    data = _filter_coefficients(48000, 5700, 0, 2)
    assert data[:3] == [0x7F, 0xFF, 0xFF]
    for frequency in (20, 1000, 5700, 20000):
        assert _response_db(data, 48000, frequency) == pytest.approx(0, abs=0.001)


@pytest.mark.parametrize("sample_rate", [8000, 44100, 48000])
@pytest.mark.parametrize("gain", [-24, -0.01, 0])
@pytest.mark.parametrize("q", [0.3, 10])
def test_limits_are_stable(sample_rate: int, gain: float, q: float) -> None:
    for frequency in (20, sample_rate / 4, sample_rate * 0.49):
        data = _filter_coefficients(sample_rate, frequency, gain, q)
        assert len(data) == 19
        _, _, _, d1, d2 = _decode(data)
        assert abs(d2) < 1
        assert abs(2 * d1) < 1 - d2


def test_defaults() -> None:
    config = EQUALIZER_SCHEMA({"filters": {"frequency": 100, "gain": -3}})
    assert config["sample_rate"] == 48000
    assert config["enabled"] is True
    assert config["filters"] == [{"frequency": 100, "gain": -3, "q": 1}]


@pytest.mark.parametrize(
    ("config", "match"),
    [
        ({"filters": []}, "length of value must be at least 1"),
        ({"filters": [FILTER] * 4}, "length of value must be at most 3"),
        ({"filters": [{**FILTER, "gain": "1dB"}]}, "value must be at most 0"),
        ({"filters": [{**FILTER, "gain": "-25dB"}]}, "value must be at least -24"),
        ({"filters": [{**FILTER, "frequency": "24kHz"}]}, "at most 23520 Hz"),
        ({"filters": [FILTER], "sample_rate": 8000}, "at most 3920 Hz"),
    ],
)
def test_invalid(config: dict[str, Any], match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        EQUALIZER_SCHEMA(config)


def test_equalizer_is_optional() -> None:
    assert "equalizer" not in CONFIG_SCHEMA({"id": "dac"})


def test_code_generation(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("equalizer.yaml"))
    assert "USE_AIC3204_EQUALIZER" in {define.name for define in CORE.defines}
    assert "dac->set_equalizer_filters(dac_equalizer, 1);" in main_cpp
    assert "dac->set_equalizer(true);" in main_cpp
    assert "plain_dac->set_equalizer" not in main_cpp


@pytest.mark.parametrize("dac", ["dac", "plain_dac"])
def test_action_needs_an_equalizer(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    tmp_path: Path,
    dac: str,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        component_config_path("equalizer.yaml").read_text()
        + "\ninterval:\n  - interval: 1s\n    then:\n"
        + f"      - aic3204.set_equalizer:\n          id: {dac}\n          enabled: false\n"
    )
    if dac == "dac":
        assert "dac->set_equalizer(false);" in generate_main(path)
    else:
        with pytest.raises(EsphomeError, match="'plain_dac' has no 'equalizer'"):
            generate_main(path)
