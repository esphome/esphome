"""Tests for the speaker_level component's validation and codegen."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components.audio import CONF_MAX_SAMPLE_RATE, CONF_MIN_SAMPLE_RATE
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


def test_window_storage_is_static_and_only_for_speakers_with_sensors(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("speaker_level.yaml"))

    # 2 s of 50 ms windows, plus 2
    assert "[sizeof(speaker_level::LevelWindow) * (42)];" in main_cpp
    assert (
        "meter->set_window_storage(std::span<speaker_level::LevelWindow>(" in main_cpp
    )
    assert "plain_meter->set_window_storage(" not in main_cpp


def test_stream_settings_and_limits_come_from_the_output_through_a_chain(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("base.yaml"))

    for speaker_id in ("meter", "plain_meter"):
        conf = _speaker_config(speaker_id)
        assert conf[CONF_SAMPLE_RATE] == 16000
        assert conf[CONF_BITS_PER_SAMPLE] == 16
        assert conf[CONF_NUM_CHANNELS] == 1
        assert conf[CONF_MIN_SAMPLE_RATE] == 16000
        assert conf[CONF_MAX_SAMPLE_RATE] == 48000


def test_a_speaker_validated_before_the_meter_inherits_through_it(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("resampler_first.yaml"))

    conf = _speaker_config("source_resampler")
    assert conf[CONF_SAMPLE_RATE] == 16000
    assert conf[CONF_NUM_CHANNELS] == 1


def test_a_passthrough_bit_depth_is_not_inherited(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("passthrough_output.yaml"))

    conf = _speaker_config("meter")
    assert conf.get(CONF_BITS_PER_SAMPLE) is None
    assert conf[CONF_SAMPLE_RATE] == 16000


def test_eight_bit_audio_passes_through(
    component_config_path: Callable[[str], Path],
) -> None:
    CORE.config_path = component_config_path("eight_bit_source.yaml")
    assert read_config({}) is not None


@pytest.mark.parametrize(
    ("file_name", "message"),
    [
        ("no_sensor_keys.yaml", "Must contain at least one of peak, rms."),
        ("short_window.yaml", "value must be at least 20ms."),
        (
            "unsupported_sample_rate.yaml",
            (
                "Invalid configuration for the speaker_level component. "
                "The sample_rate value must be at least 16000."
            ),
        ),
        (
            "limits_passed_on.yaml",
            (
                "Invalid configuration for the source_speaker component. "
                "The sample_rate value must be at least 16000."
            ),
        ),
        (
            "meter_loop.yaml",
            "The output_speaker of the speaker_level speakers form a loop.",
        ),
        ("audio_dac.yaml", "Set audio_dac on the output speaker instead."),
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
