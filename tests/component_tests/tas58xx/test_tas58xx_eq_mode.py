"""Tests for the tas58xx EQ mode switch and the while_eq_on raw biquads."""

from __future__ import annotations

from collections.abc import Callable
import math
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.tas58xx import audio_dac
from esphome.components.tas58xx.switch import CONFIG_SCHEMA, _final_validate
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import ID
import esphome.final_validate as fv
from tests.component_tests.types import SetCoreConfigCallable

CUT = [0.99980853, -1.99894535, 0.99915382, 1.99894535, -0.99896235]  # 63 Hz -4 dB Q 5
EQ_MODE_YAML = "tests/component_tests/tas58xx/test_tas58xx_eq_mode.yaml"


def _rbj(kind: str, frequency: float, q: float = 0.7071) -> list[float]:
    """RBJ high pass or low pass at 96 kHz, TI signs."""
    w0 = 2 * math.pi * frequency / 96000
    alpha = math.sin(w0) / (2 * q)
    cos = math.cos(w0)
    a0 = 1 + alpha
    b = (1 + cos) / 2 if kind == "high" else (1 - cos) / 2
    b1 = -(1 + cos) if kind == "high" else 1 - cos
    return [b / a0, b1 / a0, b / a0, 2 * cos / a0, -(1 - alpha) / a0]


def _rbj_shelf(kind: str, frequency: float, gain_db: float) -> list[float]:
    """RBJ low shelf or high shelf at 96 kHz, slope 1, TI signs."""
    a = 10 ** (gain_db / 40)
    w0 = 2 * math.pi * frequency / 96000
    alpha = math.sin(w0) / 2 * math.sqrt(2)
    cos = math.cos(w0)
    root = 2 * math.sqrt(a) * alpha
    # The high shelf is the low shelf with cos negated
    sign = 1 if kind == "low" else -1
    b0 = a * ((a + 1) - sign * (a - 1) * cos + root)
    b1 = sign * 2 * a * ((a - 1) - sign * (a + 1) * cos)
    b2 = a * ((a + 1) - sign * (a - 1) * cos - root)
    a0 = (a + 1) + sign * (a - 1) * cos + root
    a1 = -sign * 2 * ((a - 1) + sign * (a + 1) * cos)
    a2 = (a + 1) + sign * (a - 1) * cos - root
    return [b0 / a0, b1 / a0, b2 / a0, -a1 / a0, -a2 / a0]


HIGH_PASS = _rbj("high", 80)
LOW_PASS = _rbj("low", 2000)
BAND_PASS = [0.03166604, 0.0, -0.03166604, 1.93252137, -0.93666793]  # 1 kHz Q 1
BASS_CUT = _rbj_shelf("low", 100, -12)
TREBLE_CUT = _rbj_shelf("high", 8000, -9)


def _config(*entries: dict, always_on: tuple[dict, ...] = ()) -> dict:
    """Entries in while_eq_on, plus any always_on entries"""
    return {
        CONF_ID: ID("amp"),
        audio_dac.CONF_DAC_MODE: "btl",
        audio_dac.CONF_DSP_FILTERS: {
            audio_dac.CONF_ALWAYS_ON: [
                audio_dac.RAW_BIQUAD_SCHEMA(entry) for entry in always_on
            ],
            audio_dac.CONF_WHILE_EQ_ON: [
                audio_dac.WHILE_EQ_ON_SCHEMA(entry) for entry in entries
            ],
        },
    }


def _with_decimals(values: list[float], decimals: int | None) -> list[float]:
    """The values rounded to a number of decimals, then to the words the DSP runs"""
    return [
        audio_dac.decode_word(
            audio_dac.pack_coefficient(
                value if decimals is None else round(value, decimals)
            )
        )
        for value in values
    ]


@pytest.mark.parametrize("decimals", [None, 8])
@pytest.mark.parametrize("frequency", [10, 15, 20, 30, 40, 80, 500])
def test_high_pass_is_found(frequency: float, decimals: int | None) -> None:
    """Rounding leaves some gain at 0 Hz, the most at low frequencies (-54 dB at 30 Hz)."""
    values = _with_decimals(_rbj("high", frequency), decimals)
    assert audio_dac.pass_filter_type(values) == "high-pass"


@pytest.mark.parametrize("decimals", [None, 8])
@pytest.mark.parametrize("frequency", [40, 2000, 20000])
def test_low_pass_is_found(frequency: float, decimals: int | None) -> None:
    values = _with_decimals(_rbj("low", frequency), decimals)
    assert audio_dac.pass_filter_type(values) == "low-pass"


@pytest.mark.parametrize(
    "values",
    [
        CUT,
        BASS_CUT,
        TREBLE_CUT,
        _rbj_shelf("low", 20, -12),
        _rbj_shelf("low", 20, -30),
        [1.0, 0.0, 0.0, 0.0, 0.0],
    ],
)
def test_other_filters_are_not_pass_filters(values: list[float]) -> None:
    assert audio_dac.pass_filter_type(_with_decimals(values, 8)) is None


@pytest.mark.parametrize(
    ("values", "filter_type"),
    [
        (HIGH_PASS, "high-pass"),
        (_rbj("high", 30), "high-pass"),
        (LOW_PASS, "low-pass"),
        (BAND_PASS, "band-pass"),
    ],
)
def test_while_eq_on_pass_filter_is_an_error(
    values: list[float], filter_type: str
) -> None:
    config = _config({"coefficients": values})
    with pytest.raises(cv.Invalid) as error:
        audio_dac.validate_raw_biquads(config)
    assert str(error.value.msg) == (
        f"while_eq_on: entry 1 is a {filter_type} filter, which may protect your speaker. Turning EQ off would "
        "remove it. Moving it to always_on is recommended. If it is definitely required here, set "
        "ignore_eq_protection_checks: true"
    )
    assert error.value.path == ["dsp_filters", "while_eq_on", 0]


def test_pass_filter_always_on_is_allowed() -> None:
    audio_dac.validate_raw_biquads(_config(always_on=({"coefficients": HIGH_PASS},)))


def test_biquad_count_covers_both_lists() -> None:
    """The DSP runs both lists, so they share the 15 biquads of each channel."""
    left = {"coefficients": CUT, "channel": "left"}
    with pytest.raises(
        cv.Invalid, match="left channel has 16 raw biquads; the maximum is 15"
    ) as error:
        audio_dac.validate_raw_biquads(_config(*[left] * 6, always_on=(left,) * 10))
    assert error.value.path == ["dsp_filters"]


def test_always_on_has_no_override() -> None:
    """Nothing turns an always_on filter off, so the override is not an option there."""
    with pytest.raises(cv.Invalid, match="extra keys not allowed"):
        audio_dac.RAW_BIQUAD_SCHEMA(
            {"coefficients": HIGH_PASS, "ignore_eq_protection_checks": True}
        )


def test_override_allows_it_with_a_warning(caplog: pytest.LogCaptureFixture) -> None:
    audio_dac.validate_raw_biquads(
        _config(
            {
                "coefficients": HIGH_PASS,
                "ignore_eq_protection_checks": True,
            }
        )
    )
    assert (
        "while_eq_on: entry 1 (both): a pass filter is allowed by "
        "ignore_eq_protection_checks: true; turning EQ off removes the filter"
    ) in caplog.text


def test_override_with_no_effect_warns(caplog: pytest.LogCaptureFixture) -> None:
    audio_dac.validate_raw_biquads(
        _config({"coefficients": CUT, "ignore_eq_protection_checks": True})
    )
    assert (
        "while_eq_on: entry 1 (both): ignore_eq_protection_checks has no effect here; it should be removed"
        in caplog.text
    )


@pytest.mark.parametrize(
    ("values", "frequency", "cut"), [(BASS_CUT, "0 Hz", 12), (TREBLE_CUT, "48 kHz", 9)]
)
def test_while_eq_on_shelf_cut_warns(
    values: list[float], frequency: str, cut: int, caplog: pytest.LogCaptureFixture
) -> None:
    audio_dac.validate_raw_biquads(_config({"coefficients": values}))
    assert (
        f"while_eq_on: entry 1 (both): a filter that cuts {frequency} by {cut} dB: "
        f"turning EQ off raises the level there by {cut} dB"
    ) in caplog.text


@pytest.mark.parametrize(
    "config",
    [
        _config(always_on=({"coefficients": BASS_CUT},)),
        _config({"coefficients": CUT}),  # a peak cut: 0 dB at both ends
        _config({"coefficients": _rbj_shelf("low", 100, -5)}),  # within 6 dB
    ],
)
def test_no_shelf_cut_warning(config: dict, caplog: pytest.LogCaptureFixture) -> None:
    audio_dac.validate_raw_biquads(config)
    assert "turning EQ off raises" not in caplog.text


def test_generated_calls(generate_main: Callable[[str | Path], str]) -> None:
    """Entries in while_eq_on follow always_on and pass false; the switch publishes once the hub call succeeds."""
    main_cpp = generate_main(EQ_MODE_YAML)
    # The always_on peak (left only) passes true; the while_eq_on cut follows on both channels
    flat_calls = [
        line for line in main_cpp.splitlines() if "amp_flat->add_raw_biquad" in line
    ]
    assert len(flat_calls) == 2
    assert flat_calls[0].lstrip().startswith("amp_flat->add_raw_biquad(0, 255, {")
    assert flat_calls[0].endswith("}, true);")
    assert flat_calls[1].lstrip().startswith("amp_flat->add_raw_biquad(1, 0, {")
    assert flat_calls[1].endswith("}, false);")
    # DSP biquads per channel and how many are always on: the peak on the left only
    assert "amp_flat->set_raw_biquad_counts(2, 1, 1);" in main_cpp
    assert "amp_bypass->set_raw_biquad_counts(1, 1, 0);" in main_cpp
    assert "amp_flat->set_eq_mode_switch(eq_flat);" in main_cpp
    assert (
        "if (::amp_flat->set_eq_mode(state)) { entity->publish_state(state); }"
        in main_cpp
    )
    assert "eq_flat->set_restore_mode(switch_::SWITCH_RESTORE_DISABLED);" in main_cpp


def test_build_warnings(
    generate_main: Callable[[str | Path], str], caplog: pytest.LogCaptureFixture
) -> None:
    generate_main(EQ_MODE_YAML)
    assert (
        "amp_all_on: while_eq_on has no filters defined, so eq_mode has no filters to change"
    ) in caplog.text
    assert "amp_flat: while_eq_on" not in caplog.text


def test_while_eq_on_needs_an_eq_mode_switch(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Without a switch nothing turns while_eq_on off, so the list would be always on."""
    set_core_config(PlatformFramework.ESP32_IDF, full_config={"switch": []})
    with pytest.raises(
        cv.Invalid,
        match=r"while_eq_on needs a tas58xx eq_mode switch; without one these filters are always active: "
        r"move them to always_on, or add eq_mode switch",
    ) as error:
        audio_dac._final_validate(_config({"coefficients": CUT}))
    assert error.value.path == ["dsp_filters", "while_eq_on"]
    # always_on alone needs no switch
    audio_dac._final_validate(_config(always_on=({"coefficients": CUT},)))


class _FakeFinalConfig(dict):
    """Dict-backed FinalValidateConfig that finds a DAC in audio_dac by its id."""

    def get_path_for_id(self, id_: ID) -> list:
        for index, conf in enumerate(self["audio_dac"]):
            if conf[CONF_ID] == id_:
                return ["audio_dac", index, CONF_ID]
        raise KeyError(id_)

    def get_config_for_path(self, path: list) -> dict:
        return self[path[0]][path[1]]


def test_eq_mode_needs_dsp_filters() -> None:
    fv.full_config.set(_FakeFinalConfig({"audio_dac": [{CONF_ID: ID("amp")}]}))
    with pytest.raises(
        cv.Invalid,
        match=r"'eq_mode' needs DSP filters on the tas58xx \(dsp_filters\)",
    ):
        _final_validate({audio_dac.CONF_TAS58XX_ID: ID("amp"), "eq_mode": {}})


def test_second_eq_mode_switch_for_one_amplifier_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """The amplifier keeps one EQ switch, so a second one would not show the EQ state."""
    entry = {"platform": "tas58xx", "tas58xx_id": "amp", "eq_mode": {}}
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={"switch": [entry, dict(entry)]}
    )
    with pytest.raises(
        cv.Invalid,
        match=r"Only one tas58xx 'eq_mode' switch is allowed per audio_dac \('amp'\)",
    ) as error:
        _final_validate(entry)
    assert error.value.path == ["eq_mode"]


def test_eq_mode_switch_count(set_core_config: SetCoreConfigCallable) -> None:
    """Only the amplifier's eq_mode switches count, not its activate switch or another amplifier's."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        full_config={
            "switch": [
                {"platform": "tas58xx", "tas58xx_id": "amp", "activate": {}},
                {"platform": "tas58xx", "tas58xx_id": "amp", "eq_mode": {}},
                {"platform": "tas58xx", "tas58xx_id": "amp_b", "eq_mode": {}},
            ]
        },
    )
    assert audio_dac.eq_mode_switch_count("amp") == 1
    assert audio_dac.eq_mode_switch_count("amp_b") == 1


@pytest.mark.parametrize(
    "option",
    [
        {"restore_mode": "ALWAYS_OFF"},
        {"restore_state": {"state": "KEEP"}},
        {"initial_state": "OFF"},
    ],
)
def test_eq_mode_rejects_restore_options(
    set_core_config: SetCoreConfigCallable, option: dict
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(
        cv.Invalid, match="Not supported: the EQ switch is ON after every boot"
    ):
        cv.Schema(CONFIG_SCHEMA)({"eq_mode": {"name": "EQ", **option}})
