"""Tests for the i2s_audio full duplex bus."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome import config_validation as cv, final_validate as fv
from esphome.components.i2s_audio import _validate_full_duplex
from esphome.core import CORE, ID

BUS_ID = "duplex_bus"


def _device(**overrides: Any) -> dict[str, Any]:
    return {
        "platform": "i2s_audio",
        "id": ID("device", is_declaration=True),
        "i2s_audio_id": ID(BUS_ID, is_declaration=False),
        "i2s_dout_pin": 17,
        "channel": "stereo",
        "i2s_comm_fmt": "stand_i2s",
        "sample_rate": 48000,
        "bits_per_sample": 32,
        "i2s_mode": "primary",
        "use_apll": False,
        "mclk_multiple": 256,
    } | overrides


def _validate(
    microphones: list[dict[str, Any]],
    speakers: list[dict[str, Any]],
    *,
    keep_tx_active: bool = False,
) -> None:
    token = fv.full_config.set({"microphone": microphones, "speaker": speakers})
    try:
        _validate_full_duplex(ID(BUS_ID), keep_tx_active=keep_tx_active)
    finally:
        fv.full_config.reset(token)


def test_full_duplex_generates_code(
    generate_main: Callable[[str | Path], str],
) -> None:
    """The microphone and every speaker are registered with the bus and the full duplex code is enabled."""
    main_cpp = generate_main(
        "tests/component_tests/i2s_audio/test_full_duplex_multiple_speakers.yaml"
    )

    assert "duplex_bus->set_audio_in(duplex_mic);" in main_cpp
    assert "duplex_bus->set_audio_out(duplex_speaker_a);" in main_cpp
    assert "duplex_bus->set_audio_out(duplex_speaker_b);" in main_cpp
    assert "duplex_bus->set_keep_tx_active(true);" in main_cpp
    assert "USE_I2S_AUDIO_FULL_DUPLEX" in {define.name for define in CORE.defines}


def test_full_duplex_default_does_not_enable_continuous_tx(
    generate_main: Callable[[str | Path], str],
) -> None:
    """The default full-duplex bus does not enable continuous TX."""
    main_cpp = generate_main(
        "tests/component_tests/i2s_audio/test_full_duplex_default.yaml"
    )

    assert "duplex_bus->set_audio_in(duplex_mic);" in main_cpp
    assert "duplex_bus->set_audio_out(duplex_speaker_a);" in main_cpp
    assert "set_keep_tx_active" not in main_cpp
    assert "USE_I2S_AUDIO_FULL_DUPLEX" in {define.name for define in CORE.defines}


_OTHER_BUS = _device(i2s_audio_id=ID("other_bus", is_declaration=False))


@pytest.mark.parametrize(
    ("microphones", "speakers"),
    [
        pytest.param([_device(pdm=False)], [_device(spdif_mode=False)], id="matching"),
        pytest.param(
            [_device(), _OTHER_BUS], [_device(), _OTHER_BUS], id="other-bus-ignored"
        ),
        pytest.param(
            [_device()], [_device(), _device(), _device()], id="several-speakers"
        ),
    ],
)
def test_full_duplex_accepts(
    microphones: list[dict[str, Any]], speakers: list[dict[str, Any]]
) -> None:
    """Devices with the same clock and TX settings share the bus; other buses do not count."""
    _validate(microphones, speakers)


@pytest.mark.parametrize(
    ("microphones", "speakers"),
    [
        ([], [_device()]),
        ([_device()], []),
        ([_device(), _device()], [_device()]),
    ],
)
def test_full_duplex_requires_one_microphone_and_a_speaker(
    microphones: list[dict[str, Any]], speakers: list[dict[str, Any]]
) -> None:
    """Exactly one microphone and at least one speaker must use the bus."""
    with pytest.raises(cv.Invalid, match="exactly one i2s_audio microphone"):
        _validate(microphones, speakers)


@pytest.mark.parametrize(
    ("microphone", "speaker", "error_match"),
    [
        pytest.param(_device(pdm=True), _device(), "PDM microphone", id="pdm"),
        pytest.param(_device(), _device(spdif_mode=True), "SPDIF speaker", id="spdif"),
    ],
)
def test_full_duplex_rejects_unsupported_devices(
    microphone: dict[str, Any], speaker: dict[str, Any], error_match: str
) -> None:
    """PDM receive and SPDIF output cannot share the standard mode clocks."""
    with pytest.raises(cv.Invalid, match=error_match):
        _validate([microphone], [speaker])


@pytest.mark.parametrize(
    ("key", "value"),
    [
        ("sample_rate", 16000),
        ("bits_per_sample", 16),
        ("i2s_mode", "secondary"),
        ("use_apll", True),
        ("mclk_multiple", 384),
    ],
)
def test_full_duplex_rejects_mismatched_clock_settings(key: str, value: Any) -> None:
    """Settings that shape the shared clocks must match."""
    with pytest.raises(cv.Invalid, match=f"must use the same '{key}'"):
        _validate([_device()], [_device(**{key: value})])


@pytest.mark.parametrize(
    ("key", "value"),
    [
        ("i2s_dout_pin", 18),
        ("channel", "mono"),
        ("i2s_comm_fmt", "stand_msb"),
    ],
)
def test_full_duplex_rejects_mismatched_speakers(key: str, value: Any) -> None:
    """Settings that shape the TX channel must match across speakers."""
    with pytest.raises(
        cv.Invalid,
        match=f"speakers on 'full_duplex' bus '{BUS_ID}' must use the same '{key}'",
    ):
        _validate([_device()], [_device(), _device(**{key: value})])


def test_keep_tx_active_requires_primary_clock() -> None:
    """Externally clocked duplex remains valid without continuous TX."""
    secondary = _device(i2s_mode="secondary")
    _validate([secondary], [secondary])
    with pytest.raises(
        cv.Invalid, match="'keep_tx_active' requires 'i2s_mode: primary'"
    ):
        _validate([secondary], [secondary], keep_tx_active=True)
