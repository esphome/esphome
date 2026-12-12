"""Tests for the tas58xx EQ mode switch and always_on on raw biquads."""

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
BASS_CUT = _rbj_shelf("low", 100, -12)
TREBLE_CUT = _rbj_shelf("high", 8000, -9)


def _config(*entries: dict) -> dict:
    return {
        CONF_ID: ID("amp"),
        audio_dac.CONF_DAC_MODE: "btl",
        audio_dac.CONF_DSP_FILTERS: {
            audio_dac.CONF_RAW_BIQUADS: [
                audio_dac.RAW_BIQUAD_SCHEMA(entry) for entry in entries
            ],
        },
    }


def test_pass_filter_gain() -> None:
    """A high pass blocks 0 Hz, a low pass 48 kHz; a cut blocks neither."""
    assert audio_dac.pass_filter_gain(HIGH_PASS)[1] == "0 Hz"
    gain_db, frequency = audio_dac.pass_filter_gain(LOW_PASS)
    assert frequency == "48 kHz"
    assert gain_db < -60
    assert audio_dac.pass_filter_gain(CUT) is None


@pytest.mark.parametrize(
    ("values", "frequency"), [(HIGH_PASS, "0 Hz"), (LOW_PASS, "48 kHz")]
)
def test_always_on_false_on_a_pass_filter_is_an_error(
    values: list[float], frequency: str
) -> None:
    config = _config({"coefficients": values, "always_on": False})
    with pytest.raises(cv.Invalid) as error:
        audio_dac.validate_raw_biquads(config)
    message = str(error.value.msg)
    assert message.startswith(
        "raw_biquads: entry 1 (both): always_on: false on a pass filter (gain "
    )
    assert f" at {frequency}): turning EQ off would remove the filter" in message
    assert message.endswith(
        "if it is definitely required, set ignore_eq_protection_checks: true"
    )


def test_a_filter_that_blocks_completely_shows_below() -> None:
    """An ideal high pass is exactly 0 at 0 Hz (-inf dB): the message says below -120 dB."""
    config = _config(
        {
            "coefficients": [0.5, -1.0, 0.5, 0.5, 0.0],
            "channel": "left",
            "always_on": False,
        }
    )
    with pytest.raises(cv.Invalid, match=r"pass filter \(gain below -120 dB at 0 Hz\)"):
        audio_dac.validate_raw_biquads(config)


def test_pass_filter_always_on_is_allowed() -> None:
    audio_dac.validate_raw_biquads(_config({"coefficients": HIGH_PASS}))


def test_override_allows_it_with_a_warning(caplog: pytest.LogCaptureFixture) -> None:
    audio_dac.validate_raw_biquads(
        _config(
            {
                "coefficients": HIGH_PASS,
                "always_on": False,
                "ignore_eq_protection_checks": True,
            }
        )
    )
    assert (
        "raw_biquads: entry 1 (both): always_on: false on a pass filter is allowed by "
        "ignore_eq_protection_checks: true; turning EQ off removes the filter"
    ) in caplog.text


@pytest.mark.parametrize(
    "entry",
    [
        {"coefficients": CUT, "always_on": False},
        {"coefficients": HIGH_PASS},
    ],
)
def test_override_with_no_effect_warns(
    entry: dict, caplog: pytest.LogCaptureFixture
) -> None:
    audio_dac.validate_raw_biquads(
        _config({**entry, "ignore_eq_protection_checks": True})
    )
    assert (
        "raw_biquads: entry 1 (both): ignore_eq_protection_checks has no effect here; it should be removed"
        in caplog.text
    )


@pytest.mark.parametrize(
    ("values", "frequency", "cut"), [(BASS_CUT, "0 Hz", 12), (TREBLE_CUT, "48 kHz", 9)]
)
def test_always_on_false_on_a_shelf_cut_warns(
    values: list[float], frequency: str, cut: int, caplog: pytest.LogCaptureFixture
) -> None:
    audio_dac.validate_raw_biquads(
        _config({"coefficients": values, "always_on": False})
    )
    assert (
        f"raw_biquads: entry 1 (both): always_on: false on a filter that cuts {frequency} by {cut} dB: "
        f"turning EQ off raises the level there by {cut} dB"
    ) in caplog.text


@pytest.mark.parametrize(
    "entry",
    [
        {"coefficients": BASS_CUT},  # always on
        {"coefficients": CUT, "always_on": False},  # a peak cut: 0 dB at both ends
        {"coefficients": _rbj_shelf("low", 100, -5), "always_on": False},  # within 6 dB
    ],
)
def test_no_shelf_cut_warning(entry: dict, caplog: pytest.LogCaptureFixture) -> None:
    audio_dac.validate_raw_biquads(_config(entry))
    assert "turning EQ off raises" not in caplog.text


def test_generated_calls(generate_main: Callable[[str | Path], str]) -> None:
    """always_on: false is passed only when set; the switch publishes once the hub call succeeds."""
    main_cpp = generate_main(EQ_MODE_YAML)
    assert "amp_flat->add_raw_biquad(0, 0, {" in main_cpp
    assert "}, false);" in main_cpp
    # The peak keeps the stage 1 call
    flat_calls = [
        line for line in main_cpp.splitlines() if "amp_flat->add_raw_biquad" in line
    ]
    assert len(flat_calls) == 2
    assert flat_calls[0].endswith("}, false);")
    assert flat_calls[1].endswith("});")
    # DSP biquads per channel and how many are always on: the peak on the left only
    assert "amp_flat->set_raw_biquad_counts(2, 1, 1);" in main_cpp
    assert "amp_bypass->set_raw_biquad_counts(1, 1, 0);" in main_cpp
    assert "amp_flat->set_eq_mode_switch(eq_flat);" in main_cpp
    assert (
        "if (::amp_flat->set_eq_mode(state)) { entity->publish_state(state); }"
        in main_cpp
    )
    assert "eq_flat->set_restore_mode(switch_::SWITCH_RESTORE_DISABLED);" in main_cpp
    assert "amp_no_switch->set_eq_mode_switch(" not in main_cpp


def test_build_warnings(
    generate_main: Callable[[str | Path], str], caplog: pytest.LogCaptureFixture
) -> None:
    generate_main(EQ_MODE_YAML)
    assert (
        "amp_all_on: every EQ entry is always_on: true, so eq_mode changes no filter; "
        "turning it on or off will result in audio output muting briefly"
    ) in caplog.text
    assert (
        "amp_no_switch: raw_biquads: entry 1 (both): always_on: false has no effect without an "
        "eq_mode switch"
    ) in caplog.text
    assert "amp_flat: every EQ entry is always_on" not in caplog.text
    assert (
        "amp_flat: raw_biquads: entry 1 (both): always_on: false has no effect"
        not in caplog.text
    )


class _FakeFinalConfig(dict):
    """Dict-backed FinalValidateConfig that finds a DAC in audio_dac by its id."""

    def get_path_for_id(self, id_: ID) -> list:
        for index, conf in enumerate(self["audio_dac"]):
            if conf[CONF_ID] == id_:
                return ["audio_dac", index, CONF_ID]
        raise KeyError(id_)

    def get_config_for_path(self, path: list) -> dict:
        return self[path[0]][path[1]]


def test_eq_mode_needs_an_eq_entry() -> None:
    fv.full_config.set(_FakeFinalConfig({"audio_dac": [{CONF_ID: ID("amp")}]}))
    with pytest.raises(
        cv.Invalid,
        match=r"'eq_mode' needs at least one EQ entry on the tas58xx \(raw_biquads\)",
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
