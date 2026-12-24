"""Tests for tas58xx raw biquads: packing, placement and the configuration checks."""

from __future__ import annotations

from collections.abc import Callable
import math
from pathlib import Path
import re

import pytest

from esphome import config_validation as cv
from esphome.components.tas58xx import audio_dac
from esphome.const import PlatformFramework
from esphome.core import CORE
from tests.component_tests.types import SetCoreConfigCallable

FLAT = [1.0, 0.0, 0.0, 0.0, 0.0]
CUT = [0.99980853, -1.99894535, 0.99915382, 1.99894535, -0.99896235]  # 63 Hz -4 dB Q 5
BOOST = [1.00563275, -1.97418004, 0.97022009, 1.97418004, -0.97585284]
TABLE = re.compile(
    r"static const tas58xx::RawBiquad (\w+)_raw_biquads\w*\[\] = (.*?);", re.DOTALL
)
ROW = re.compile(
    r"\.words = \{([^}]*)\},\s*\.bq = \{(\d+), (\d+)\},\s*\.always_on = true"
)


def _config(*entries: dict, dac_mode: str = "btl") -> dict:
    return {
        audio_dac.CONF_DAC_MODE: dac_mode,
        audio_dac.CONF_DSP_FILTERS: {
            audio_dac.CONF_ALWAYS_ON: [
                audio_dac.RAW_BIQUAD_SCHEMA(entry) for entry in entries
            ],
        },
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


@pytest.mark.parametrize(
    ("word", "value"),
    [
        (0x08000000, 1.0),
        (0x7FFFFFFF, 16.0 - 2**-27),  # largest value
        (0x80000000, -16.0),  # smallest value
        (0xFFFFFFFF, -(2**-27)),
        (0x00000000, 0.0),
    ],
)
def test_decode_word(word: int, value: float) -> None:
    """The DSP reads a word as word / 2^27, two's complement; the decode is exact."""
    assert audio_dac.decode_word(word) == value


def test_words_are_used_as_given() -> None:
    words = [0x07FB2FA0, 0xF00E1A3C, 0x07F6BBBD, 0x0FF1E5C4, 0xF80E14A4]
    entry = audio_dac.RAW_BIQUAD_SCHEMA({"words": words, "channel": "left"})
    assert audio_dac.raw_biquad_words(entry) == words


def test_placement_and_generated_table(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Each channel takes BQ1, BQ2 ... in YAML order; PBTL puts both on the left only; no table without entries."""
    main_cpp = generate_main(
        "tests/component_tests/tas58xx/test_tas58xx_raw_biquads.yaml"
    )
    rows = [
        (table[1], int(row[2]), int(row[3]), row[1].replace(" ", "").split(","))
        for table in TABLE.finditer(main_cpp)
        for row in ROW.finditer(table[2])
    ]
    no = audio_dac.NO_BQ
    assert [(amp, left, right) for amp, left, right, _ in rows] == [
        ("amp_btl", 0, 0),
        ("amp_btl", 1, no),
        ("amp_btl", no, 1),
        ("amp_btl", no, 2),
        ("amp_btl", 2, no),
        ("amp_pbtl", 0, no),
    ]
    assert rows[0][3] == [f"0x{audio_dac.pack_coefficient(v):08X}" for v in CUT]
    assert rows[4][3] == [
        "0x07FB2FA0",
        "0xF00E1A3C",
        "0x07F6BBBD",
        "0x0FF1E5C4",
        "0xF80E14A4",
    ]
    assert rows[5][3] == [
        "0x08000000",
        "0x00000000",
        "0x00000000",
        "0x00000000",
        "0x00000000",
    ]
    # DSP biquads per channel, then always on (all by default); PBTL counts on the left only; none without entries
    assert "amp_btl->set_raw_biquad_counts(3, 3, 6);" in main_cpp
    assert "amp_pbtl->set_raw_biquad_counts(1, 0, 1);" in main_cpp
    assert "amp_none->set_raw_biquad_counts(" not in main_cpp
    assert "USE_TAS58XX_DSP_FILTERS" in {define.name for define in CORE.defines}
    assert "amp_btl->set_raw_biquads(" in main_cpp
    assert "amp_none->set_raw_biquads(" not in main_cpp


def test_no_raw_biquad_code_without_entries(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A configuration without raw biquads gets no raw biquad define or calls."""
    main_cpp = generate_main(
        "tests/component_tests/tas58xx/test_tas58xx_activate_switch.yaml"
    )
    assert "set_raw_biquad_counts" not in main_cpp
    assert "set_raw_biquads" not in main_cpp
    assert "USE_TAS58XX_DSP_FILTERS" not in {define.name for define in CORE.defines}


@pytest.mark.parametrize(
    "entry",
    [
        {"coefficients": CUT},
        # Exactly flat as the DSP reads words (word / 2^27)
        {"words": [0x08000000, 0xF0000002, 0x07FFFFFF, 0x0FFFFFFE, 0xF8000001]},
    ],
)
def test_no_boost_without_channel_is_both(entry: dict) -> None:
    config = _config(entry)
    audio_dac.validate_raw_biquads(config)
    assert audio_dac.raw_biquads(config)[0]["channel"] == "both"


@pytest.mark.parametrize(
    ("dac_mode", "advice"),
    [
        ("btl", "set channel: left or right (or both"),
        ("pbtl", "set channel: left (or both"),
    ],
)
def test_boost_without_channel_is_an_error(dac_mode: str, advice: str) -> None:
    message = _error(
        _config({"coefficients": CUT}, {"coefficients": BOOST}, dac_mode=dac_mode)
    )
    assert message.startswith(
        "Raw biquad 2 has no channel: channel required on a filter that boosts (up to +"
    )
    assert advice in message


@pytest.mark.parametrize("channel", ["left", "right", "both"])
def test_boost_with_channel_is_allowed(channel: str) -> None:
    audio_dac.validate_raw_biquads(_config({"coefficients": BOOST, "channel": channel}))


def _peaking(frequency: float, q: float, gain_db: float) -> list[float]:
    """RBJ peaking EQ designed at 96 kHz, TI signs."""
    a = 10 ** (gain_db / 40)
    w0 = 2 * math.pi * frequency / 96000
    alpha = math.sin(w0) / (2 * q)
    a0 = 1 + alpha / a
    return [
        (1 + alpha * a) / a0,
        -2 * math.cos(w0) / a0,
        (1 - alpha * a) / a0,
        2 * math.cos(w0) / a0,
        -(1 - alpha / a) / a0,
    ]


@pytest.mark.parametrize(
    ("frequency", "q"),
    # Narrow peaks, including some near DC and near Nyquist
    [(1000, 20), (10000, 1000), (20, 50), (47900, 20), (47500, 1000)],
)
def test_peak_gain_finds_a_narrow_peak(frequency: float, q: float) -> None:
    peak_db, peak_hz = audio_dac.peak_gain(_peaking(frequency, q, 1.0))
    assert peak_db == pytest.approx(1.0, abs=0.001)
    assert peak_hz == pytest.approx(frequency, rel=0.001)


@pytest.mark.parametrize(
    ("entry", "boost"),
    [
        # +1 dB at about 9995 Hz, narrower than any fixed sweep step (pole radius 0.99986)
        (
            {"words": [0x08000930, 0xF34E0BF0, 0x07FF603F, 0x0CB1F410, 0xF8009691]},
            "+1.0 dB at 9995 Hz",
        ),
        ({"coefficients": [0.00002, 0.0, 0.0, 0.99999, 0.0]}, "+6.0 dB at 0 Hz"),  # DC
        # Near Nyquist
        (
            {"words": [0x0800C507, 0x0FF34C1B, 0x07F29D77, 0xF00CB3E5, 0xF80C9D81]},
            "+1.0 dB at 47900 Hz",
        ),
        # Narrow peaks, about 0.2 Hz and 1e-4 Hz wide, missed when the terms were floats
        (
            {"words": [0x08000017, 0xFEC2C49C, 0x07FFF816, 0x013D3B64, 0xF80007D3]},
            "+0.2 dB at 22815 Hz",
        ),
        (
            {"words": [0x07FC8A7A, 0x06F43A50, 0x07FC8A77, 0xF908C704, 0xF8000001]},
            "+61.9 dB at 30882 Hz",
        ),
        # At Nyquist
        ({"coefficients": [1.0, -0.2, 0.0, 0.0, 0.0]}, "+1.6 dB at 48000 Hz"),
    ],
)
def test_boost_anywhere_without_channel_is_an_error(entry: dict, boost: str) -> None:
    message = _error(_config(entry))
    assert message.startswith(
        f"Raw biquad 1 has no channel: channel required on a filter that boosts (up to {boost})"
    )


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
        ({"coefficients": [16.5, 0.0, 0.0, 0.0, 0.0]}, "value must be at most 16.0"),
        ({"coefficients": [-16.5, 0.0, 0.0, 0.0, 0.0]}, "value must be at least -16.0"),
        (
            {"coefficients": [math.nan, 0.0, 0.0, 0.0, 0.0]},
            "value must be at least -16.0",
        ),
        (
            {"words": [0x08000000, 0, 0, 0, 0x100000000]},
            "value must be at most 4294967295",
        ),
        ({"words": [-1, 0, 0, 0, 0]}, "value must be at least 0"),
    ],
)
def test_schema_errors(entry: dict, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        audio_dac.RAW_BIQUAD_SCHEMA(entry)


@pytest.mark.parametrize(
    ("entry", "message"),
    [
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


@pytest.mark.parametrize(
    ("config", "path"),
    [
        (
            _config({"coefficients": CUT}, {"coefficients": BOOST}),
            ["dsp_filters", "always_on", 1],
        ),
        (
            _config({"coefficients": FLAT, "channel": "right"}, dac_mode="pbtl"),
            ["dsp_filters", "always_on", 0, "channel"],
        ),
        (
            _config(*[{"coefficients": FLAT, "channel": "left"}] * 16),
            ["dsp_filters"],
        ),
    ],
)
def test_error_path_is_under_dsp_filters(config: dict, path: list) -> None:
    with pytest.raises(cv.Invalid) as error:
        audio_dac.validate_raw_biquads(config)
    assert error.value.path == path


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


@pytest.mark.parametrize(
    "platform", [PlatformFramework.ESP8266_ARDUINO, PlatformFramework.RP2040_ARDUINO]
)
@pytest.mark.parametrize("dsp_filters", [{}, {"always_on": [{"coefficients": CUT}]}])
def test_dsp_filters_rejected_without_esp32(
    set_core_config: SetCoreConfigCallable,
    platform: PlatformFramework,
    dsp_filters: dict,
) -> None:
    """dsp_filters, even empty, is ESP32 only."""
    set_core_config(platform)
    with pytest.raises(cv.Invalid, match="only available on"):
        audio_dac.CONFIG_SCHEMA({"model": "tas5805m", "dsp_filters": dsp_filters})


def test_update_interval_never_is_an_error_with_raw_biquads(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The status poll retries a failed EQ write and restarts it after the amplifier is turned on."""
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(
        cv.Invalid,
        match="update_interval: never is not allowed with DSP filters; set a valid update_interval",
    ) as error:
        audio_dac.CONFIG_SCHEMA(
            {
                "model": "tas5805m",
                "update_interval": "never",
                "dsp_filters": {"always_on": [{"coefficients": CUT}]},
            }
        )
    assert error.value.path == ["update_interval"]


@pytest.mark.parametrize(
    "entries", [{}, {"dsp_filters": {}}, {"dsp_filters": {"always_on": []}}]
)
def test_update_interval_never_without_raw_biquad_entries(
    set_core_config: SetCoreConfigCallable, entries: dict
) -> None:
    """No entries, no EQ write for the poll to retry."""
    set_core_config(PlatformFramework.ESP32_IDF)
    audio_dac.CONFIG_SCHEMA(
        {"model": "tas5805m", "update_interval": "never", **entries}
    )
