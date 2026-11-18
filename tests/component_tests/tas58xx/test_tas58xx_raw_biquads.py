"""Tests for tas58xx raw biquads: packing, placement and the configuration checks."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components.tas58xx import audio_dac

FLAT = [1.0, 0.0, 0.0, 0.0, 0.0]
CUT = [0.99980853, -1.99894535, 0.99915382, 1.99894535, -0.99896235]  # 63 Hz -4 dB Q 5
BOOST = [1.00563275, -1.97418004, 0.97022009, 1.97418004, -0.97585284]
ADD = re.compile(r"(\w+)->add_raw_biquad\((\d+), (\d+), \{([^}]*)\}\);")


def _config(*entries: dict, dac_mode: str = "btl") -> dict:
    return {
        audio_dac.CONF_DAC_MODE: dac_mode,
        audio_dac.CONF_RAW_BIQUADS: [
            audio_dac.RAW_BIQUAD_SCHEMA(entry) for entry in entries
        ],
    }


def _error(config: dict) -> str:
    with pytest.raises(cv.Invalid) as error:
        audio_dac.validate_raw_biquads(config)
    return str(error.value.msg)


@pytest.mark.parametrize(
    ("value", "word"),
    [
        (1.0, 0x08000000),
        (16.0, 0x7FFFFFFF),  # largest value
        (-16.0, 0x80000001),
        (8.0, 0x40000000),  # 8 x unit is exactly half an LSB: rounded away from zero
        (-8.0, 0xC0000000),
        (0.0, 0x00000000),
        (-1.0 / audio_dac.COEFFICIENT_UNIT, 0xFFFFFFFF),
    ],
)
def test_pack_coefficient(value: float, word: int) -> None:
    """Unit (2^31 - 1) / 16, rounded half away from zero, two's complement."""
    assert audio_dac.pack_coefficient(value) == word


def test_words_are_used_as_given() -> None:
    words = [0x07FB2FA0, 0xF00E1A3C, 0x07F6BBBD, 0x0FF1E5C4, 0xF80E14A4]
    entry = audio_dac.RAW_BIQUAD_SCHEMA({"words": words, "channel": "left"})
    assert audio_dac.raw_biquad_words(entry) == words


def test_placement_and_generated_calls(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Each channel takes BQ1, BQ2 ... in YAML order; PBTL puts both on the left only; no calls without entries."""
    main_cpp = generate_main(
        "tests/component_tests/tas58xx/test_tas58xx_raw_biquads.yaml"
    )
    calls = [
        (m[1], int(m[2]), int(m[3]), m[4].replace(" ", "").split(","))
        for m in ADD.finditer(main_cpp)
    ]
    no = audio_dac.NO_BQ
    assert [(amp, left, right) for amp, left, right, _ in calls] == [
        ("amp_btl", 0, 0),
        ("amp_btl", 1, no),
        ("amp_btl", no, 1),
        ("amp_btl", no, 2),
        ("amp_btl", 2, no),
        ("amp_pbtl", 0, no),
    ]
    assert calls[0][3] == [f"0x{audio_dac.pack_coefficient(v):08X}" for v in CUT]
    assert calls[4][3] == [
        "0x07FB2FA0",
        "0xF00E1A3C",
        "0x07F6BBBD",
        "0x0FF1E5C4",
        "0xF80E14A4",
    ]
    assert calls[5][3] == [
        "0x08000000",
        "0x00000000",
        "0x00000000",
        "0x00000000",
        "0x00000000",
    ]
    # DSP biquads per channel for the logs; PBTL counts on the left only; none without entries
    assert "amp_btl->set_raw_biquad_counts(3, 3);" in main_cpp
    assert "amp_pbtl->set_raw_biquad_counts(1, 0);" in main_cpp
    assert "amp_none->set_raw_biquad_counts(" not in main_cpp


def test_cut_without_channel_is_both() -> None:
    config = _config({"coefficients": CUT})
    audio_dac.validate_raw_biquads(config)
    assert config[audio_dac.CONF_RAW_BIQUADS][0]["channel"] == "both"


def test_boost_without_channel_is_an_error() -> None:
    message = _error(_config({"coefficients": CUT}, {"coefficients": BOOST}))
    assert message.startswith(
        "raw_biquads: entry 2 (channel not set): channel required on a filter that boosts (up to +"
    )
    assert "set channel: left or right" in message


@pytest.mark.parametrize("channel", ["left", "right", "both"])
def test_boost_with_channel_is_allowed(channel: str) -> None:
    audio_dac.validate_raw_biquads(_config({"coefficients": BOOST, "channel": channel}))


def test_peak_gain_finds_a_narrow_peak() -> None:
    """A Q 20 peak of +1 dB at 1 kHz, designed at 96 kHz (RBJ peaking EQ, TI signs)."""
    import math

    a = 10 ** (1 / 40)
    w0 = 2 * math.pi * 1000 / 96000
    alpha = math.sin(w0) / (2 * 20)
    a0 = 1 + alpha / a
    values = [
        (1 + alpha * a) / a0,
        -2 * math.cos(w0) / a0,
        (1 - alpha * a) / a0,
        2 * math.cos(w0) / a0,
        -(1 - alpha / a) / a0,
    ]
    peak_db, peak_hz = audio_dac.peak_gain(values)
    assert peak_db == pytest.approx(1.0, abs=0.01)
    assert peak_hz == pytest.approx(1000, rel=0.005)


@pytest.mark.parametrize(
    ("entry", "message"),
    [
        (
            {"coefficients": FLAT, "words": [0] * 5},
            "Cannot specify more than one of coefficients, words",
        ),
        ({}, "Must contain exactly one of coefficients, words"),
        (
            {"coefficients": [1.0, 0.0, 0.0, 0.0]},
            "coefficients must have exactly 5 values: b0 b1 b2 a1 a2",
        ),
        ({"words": [0] * 6}, "words must have exactly 5 values: b0 b1 b2 a1 a2"),
    ],
)
def test_schema_errors(entry: dict, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        audio_dac.RAW_BIQUAD_SCHEMA(entry)


@pytest.mark.parametrize(
    ("entry", "message"),
    [
        (
            {"coefficients": [16.5, 0.0, 0.0, 0.0, 0.0], "channel": "left"},
            "coefficient b0 = 16.5 does not fit the DSP's 5.27 format",
        ),
        (
            {"words": [0x08000000, 0, 0, 0, 0x100000000], "channel": "left"},
            "word a2 = 4294967296 is not a 32-bit word",
        ),
        (
            {"coefficients": [1.0, 0.0, 0.0, 0.0, 1.0], "channel": "left"},
            "Raw biquad 1 is unstable: check that a1 and a2 use the TI sign convention",
        ),
        (
            # Textbook signs for a1, a2 instead of TI signs
            {
                "coefficients": [1.0, 0.0, 0.0, -1.99894535, 0.99896235],
                "channel": "left",
            },
            "Raw biquad 1 is unstable",
        ),
        (
            {"coefficients": [0.0, 0.0, 0.0, 0.0, 0.0], "channel": "left"},
            "Raw biquad 1 has b0, b1 and b2 all 0, which silences its channel",
        ),
    ],
)
def test_value_errors(entry: dict, message: str) -> None:
    assert _error(_config(entry)).startswith(message)


def test_right_is_an_error_with_pbtl() -> None:
    message = _error(
        _config({"coefficients": FLAT, "channel": "right"}, dac_mode="pbtl")
    )
    assert message == (
        "Channel 'right' is not available with dac_mode 'pbtl'; PBTL outputs the left channel"
    )


def test_fifteen_per_channel() -> None:
    audio_dac.validate_raw_biquads(_config(*[{"coefficients": FLAT}] * 15))
    # PBTL counts both on the left only
    audio_dac.validate_raw_biquads(
        _config(*[{"coefficients": FLAT}] * 15, dac_mode="pbtl")
    )
    entries = [{"coefficients": FLAT}] * 15 + [
        {"coefficients": FLAT, "channel": "right"}
    ]
    assert (
        _error(_config(*entries))
        == "right channel has 16 raw biquads; the maximum is 15"
    )
    assert (
        _error(_config(*[{"coefficients": FLAT, "channel": "left"}] * 16))
        == "left channel has 16 raw biquads; the maximum is 15"
    )


def test_warning_below_400khz(
    generate_main: Callable[[str | Path], str], caplog: pytest.LogCaptureFixture
) -> None:
    """Raw biquads on a bus below 400 kHz give a build warning with the bus time."""
    generate_main(
        "tests/component_tests/tas58xx/test_tas58xx_raw_biquads_slow_i2c.yaml"
    )
    # Default 50 kHz; one item for the EQ control and two for the flat biquad on both channels
    assert (
        "amp_slow: I2C frequency 50kHz is below 400kHz: writing the EQ takes about 14 ms of bus time"
        in caplog.text
    )


def test_no_warning_at_400khz(
    generate_main: Callable[[str | Path], str], caplog: pytest.LogCaptureFixture
) -> None:
    generate_main("tests/component_tests/tas58xx/test_tas58xx_raw_biquads.yaml")
    assert "below 400kHz" not in caplog.text
