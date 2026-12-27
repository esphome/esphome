"""Tests for checking the formats a pipeline's media sources advertise against its speaker."""

from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

_BASE = """
esphome:
  name: test

esp32:
  variant: {variant}
  framework:
    type: esp-idf

wifi:
  ap:

i2s_audio:
  - id: i2s_bus
    i2s_lrclk_pin: 4
    i2s_bclk_pin: 5

speaker:
  - platform: i2s_audio
    id: spk
    i2s_audio_id: i2s_bus
    i2s_dout_pin: 6
    dac_type: external
{speaker_options}

sendspin:

media_source:
  - platform: sendspin
    id: sendspin_source
    formats:
      - sample_rate: {sample_rate}
        bits_per_sample: 24

media_player:
  - platform: speaker_source
    name: Player
    media_pipeline:
      speaker: spk
      format: FLAC
      sources:
        - sendspin_source
"""


def _write_config(
    tmp_path: Path, variant: str, speaker_options: str, sample_rate: int
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        _BASE.format(
            variant=variant, speaker_options=speaker_options, sample_rate=sample_rate
        )
    )
    CORE.config_path = path


@pytest.mark.parametrize(
    ("variant", "speaker_options", "sample_rate", "limit"),
    [
        pytest.param(
            "esp32s3", "    mclk_multiple: 512", 192000, 157035, id="s3_mclk_512"
        ),
        pytest.param(
            "esp32s31",
            "    mclk_multiple: 256\n    use_apll: false",
            96000,
            78517,
            id="s31_no_apll",
        ),
        pytest.param(
            "esp32s3",
            "    i2s_mode: secondary\n    sample_rate: 48000",
            96000,
            48000,
            id="secondary_fixed_rate",
        ),
    ],
)
def test_format_the_speaker_cannot_play_rejected(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    variant: str,
    speaker_options: str,
    sample_rate: int,
    limit: int,
) -> None:
    _write_config(tmp_path, variant, speaker_options, sample_rate)

    assert read_config({}) is None
    out = capsys.readouterr().out
    assert f"media source sendspin_source ({sample_rate} Hz, 24-bit format)" in out
    assert f"value must be at most {limit}" in out


@pytest.mark.parametrize(
    ("variant", "speaker_options", "sample_rate"),
    [
        pytest.param("esp32s3", "    mclk_multiple: 512", 96000, id="s3_mclk_512"),
        pytest.param(
            "esp32s3",
            "    i2s_mode: secondary\n    sample_rate: 48000",
            48000,
            id="secondary_fixed_rate",
        ),
    ],
)
def test_format_the_speaker_can_play_accepted(
    tmp_path: Path, variant: str, speaker_options: str, sample_rate: int
) -> None:
    _write_config(tmp_path, variant, speaker_options, sample_rate)

    assert read_config({}) is not None
