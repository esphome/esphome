"""Tests for the speaker_level component's validation and codegen."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.config import read_config
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_ID,
    CONF_NUM_CHANNELS,
    CONF_SAMPLE_RATE,
)
from esphome.core import CORE


def _speaker_config(speaker_id: str) -> dict[str, Any]:
    return next(
        conf for conf in CORE.config["speaker"] if conf[CONF_ID].id == speaker_id
    )


def test_codegen_passes_the_output_speaker_and_sets_the_sensors(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("speaker_level.yaml"))

    assert "new(meter) speaker_level::SpeakerLevel(i2s_out);" in main_cpp
    assert "new(plain_meter) speaker_level::SpeakerLevel(meter);" in main_cpp
    assert "meter->set_measurement_duration(50);" in main_cpp
    # The default window matches sound_level
    assert "plain_meter->set_measurement_duration(1000);" in main_cpp
    assert "meter->set_peak_sensor(" in main_cpp
    assert "meter->set_rms_sensor(" in main_cpp
    assert "plain_meter->set_peak_sensor(" not in main_cpp


def test_stream_settings_are_inherited_through_a_chain(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("base.yaml"))

    for speaker_id in ("meter", "plain_meter"):
        conf = _speaker_config(speaker_id)
        assert conf[CONF_SAMPLE_RATE] == 16000
        assert conf[CONF_BITS_PER_SAMPLE] == 16
        assert conf[CONF_NUM_CHANNELS] == 1


@pytest.mark.parametrize(
    ("file_name", "message"),
    [
        ("no_sensor_keys.yaml", "peak"),
        ("short_window.yaml", "value must be at least"),
        ("unsupported_sample_rate.yaml", "speaker_level"),
        ("eight_bit_source.yaml", "bits_per_sample"),
    ],
)
def test_invalid_configs_are_rejected(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    file_name: str,
    message: str,
) -> None:
    CORE.config_path = component_config_path(file_name)
    assert read_config({}) is None
    assert message in capsys.readouterr().out
