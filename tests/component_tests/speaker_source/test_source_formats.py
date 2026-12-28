"""Tests for checking the formats a pipeline's media sources advertise against its speaker."""

from collections.abc import Callable
from pathlib import Path
import re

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
{source_options}

media_player:
  - platform: speaker_source
    name: Player
    media_pipeline:
      speaker: spk
      format: FLAC
      sources:
        - sendspin_source
"""


_SECONDARY_44100 = "    i2s_mode: secondary\n    sample_rate: 44100"


def _formats(sample_rate: int, bits_per_sample: int = 24) -> str:
    return (
        f"    formats:\n      - sample_rate: {sample_rate}\n"
        f"        bits_per_sample: {bits_per_sample}"
    )


def _write_config(
    tmp_path: Path, variant: str, speaker_options: str, source_options: str
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        _BASE.format(
            variant=variant,
            speaker_options=speaker_options,
            source_options=source_options,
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
    _write_config(tmp_path, variant, speaker_options, _formats(sample_rate))

    assert read_config({}) is None
    out = capsys.readouterr().out
    assert f"media source sendspin_source ({sample_rate} Hz, 24-bit format)" in out
    assert f"value must be at most {limit}" in out
    assert "default format" not in out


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
    _write_config(tmp_path, variant, speaker_options, _formats(sample_rate))

    assert read_config({}) is not None


def test_default_format_the_speaker_cannot_play_gives_a_hint(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """Without formats, sendspin's 48 kHz default fails on a speaker fixed at 44.1 kHz."""
    _write_config(tmp_path, "esp32s3", _SECONDARY_44100, "")

    assert read_config({}) is None
    out = capsys.readouterr().out
    assert "media source sendspin_source (48000 Hz, 16-bit format)" in out
    assert "value must be at most 44100. This is sendspin" in out
    assert (
        "This is sendspin's default format, as 'formats' is not set. Set 'formats' to "
        "rates the speaker supports, for example "
        "'formats: [{sample_rate: 44100, bits_per_sample: 16}]'."
    ) in out


def test_formats_set_for_a_fixed_rate_speaker_accepted(tmp_path: Path) -> None:
    _write_config(tmp_path, "esp32s3", _SECONDARY_44100, _formats(44100, 16))

    assert read_config({}) is not None


_SPDIF = "    spdif_mode: true\n    use_apll: true\n    channel: stereo\n    sample_rate: 48000"


_CHANNELS_HINT = (
    "'channels' lists the channel counts sendspin may send; set it to the ones the speaker "
    "supports, for example 'channels: [2]'."
)


@pytest.mark.parametrize(
    ("channels", "accepted"),
    [
        pytest.param("[1]", False, id="mono"),
        pytest.param("[2, 1]", False, id="stereo_and_mono"),
        pytest.param("[2]", True, id="stereo"),
    ],
)
def test_channels_checked_against_the_speaker(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], channels: str, accepted: bool
) -> None:
    """An SPDIF speaker plays only stereo, so a source set to send mono is rejected with the hint."""
    _write_config(
        tmp_path, "esp32s2", _SPDIF, f"{_formats(48000, 16)}\n    channels: {channels}"
    )

    assert (read_config({}) is not None) is accepted
    out = capsys.readouterr().out
    assert ("media source sendspin_source (1-channel format)" in out) is not accepted
    assert (_CHANNELS_HINT in out) is not accepted


_CHANNELS_RE = re.compile(r"\.channels = (\d+),")


@pytest.mark.parametrize(
    ("variant", "speaker_options", "expected"),
    [
        pytest.param("esp32s2", _SPDIF, {2}, id="stereo_only_spdif"),
        pytest.param("esp32s3", "", {1, 2}, id="primary_stereo_and_mono"),
    ],
)
def test_default_channels_fit_the_speaker(
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    variant: str,
    speaker_options: str,
    expected: set[int],
) -> None:
    """Without 'channels', sendspin advertises the default counts its speaker supports."""
    _write_config(tmp_path, variant, speaker_options, _formats(48000, 16))

    main_cpp = generate_main(tmp_path / "test.yaml")

    assert set(map(int, _CHANNELS_RE.findall(main_cpp))) == expected
