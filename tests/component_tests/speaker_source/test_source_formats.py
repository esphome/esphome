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
{bus_options}
{microphone}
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


# The microphone a full duplex bus needs; its format matches _MONO_16000
_DUPLEX_MICROPHONE = """
microphone:
  - platform: i2s_audio
    id: mic
    i2s_audio_id: i2s_bus
    i2s_din_pin: 7
    adc_type: external
    sample_rate: 16000
    bits_per_sample: 16bit
    channel: left
"""
_MONO_16000 = "    sample_rate: 16000\n    bits_per_sample: 16bit\n    channel: left"

_SECONDARY_44100 = "    i2s_mode: secondary\n    sample_rate: 44100"


def _formats(sample_rate: int, bits_per_sample: int = 24) -> str:
    return (
        f"    formats:\n      - sample_rate: {sample_rate}\n"
        f"        bits_per_sample: {bits_per_sample}"
    )


def _write_config(
    tmp_path: Path,
    variant: str,
    speaker_options: str,
    source_options: str,
    full_duplex: bool = False,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        _BASE.format(
            variant=variant,
            speaker_options=speaker_options,
            source_options=source_options,
            bus_options="    full_duplex: true" if full_duplex else "",
            microphone=_DUPLEX_MICROPHONE if full_duplex else "",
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
        pytest.param("esp32s3", _SECONDARY_44100, 44100, id="secondary_44100"),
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


_SPDIF = "    spdif_mode: true\n    use_apll: true\n    channel: stereo\n    sample_rate: 48000"


def _channels_hint(channels: str) -> str:
    return (
        "'channels' lists the channel counts sendspin may send; set it to the ones the speaker "
        f"supports, here 'channels: {channels}'."
    )


def test_channels_the_speaker_plays_accepted(tmp_path: Path) -> None:
    """An SPDIF speaker plays only stereo, which the source is set to send."""
    _write_config(
        tmp_path, "esp32s2", _SPDIF, f"{_formats(48000, 16)}\n    channels: [2]"
    )

    assert read_config({}) is not None


@pytest.mark.parametrize(
    (
        "variant",
        "speaker_options",
        "source_options",
        "full_duplex",
        "channels",
        "refused",
        "hint",
    ),
    [
        pytest.param(
            "esp32s2",
            _SPDIF,
            _formats(48000, 16),
            False,
            "[2, 1]",
            "1-channel",
            "[2]",
            id="stereo_only_spdif",
        ),
        pytest.param(
            "esp32s2",
            _SPDIF,
            _formats(48000, 16),
            False,
            "[1]",
            "1-channel",
            "[2]",
            id="mono_into_stereo_only_spdif",
        ),
        pytest.param(
            "esp32s3",
            _MONO_16000,
            _formats(16000, 16),
            True,
            "[2, 1]",
            "2-channel",
            "[1]",
            id="mono_only_full_duplex",
        ),
    ],
)
def test_channels_hint_names_the_counts_the_speaker_supports(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    variant: str,
    speaker_options: str,
    source_options: str,
    full_duplex: bool,
    channels: str,
    refused: str,
    hint: str,
) -> None:
    _write_config(
        tmp_path,
        variant,
        speaker_options,
        f"{source_options}\n    channels: {channels}",
        full_duplex=full_duplex,
    )

    assert read_config({}) is None
    out = capsys.readouterr().out
    assert f"media source sendspin_source ({refused} format)" in out
    assert _channels_hint(hint) in out


@pytest.mark.parametrize(
    ("full_duplex", "sample_rate", "accepted"),
    [
        pytest.param(True, 48000, False, id="full_duplex_other_rate"),
        pytest.param(True, 16000, True, id="full_duplex_bus_rate"),
        pytest.param(False, 48000, True, id="not_full_duplex_other_rate"),
    ],
)
def test_full_duplex_speaker_plays_only_its_configured_rate(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    full_duplex: bool,
    sample_rate: int,
    accepted: bool,
) -> None:
    """A full duplex bus is clocked at the configured rate, so a source format at another rate is refused."""
    _write_config(
        tmp_path,
        "esp32s3",
        _MONO_16000,
        _formats(sample_rate, 16),
        full_duplex=full_duplex,
    )

    assert (read_config({}) is not None) is accepted
    assert (
        f"media source sendspin_source ({sample_rate} Hz, 16-bit format)"
        in capsys.readouterr().out
    ) is not accepted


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


@pytest.mark.parametrize(
    ("id_line", "speaker_ref", "speaker"),
    [
        pytest.param("    id: spk\n", "speaker: spk", "speaker 'spk'", id="named"),
        # A speaker without an id only gets its generated name after its limits are registered
        pytest.param("", "speaker:", "the i2s_audio speaker", id="unnamed"),
    ],
)
def test_full_duplex_refusal_names_the_speaker(
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
    id_line: str,
    speaker_ref: str,
    speaker: str,
) -> None:
    """The error names the speaker by the id the user wrote, and never by a generated one."""
    path = tmp_path / "test.yaml"
    path.write_text(
        _BASE.format(
            variant="esp32s3",
            speaker_options=_MONO_16000,
            source_options=_formats(48000, 16),
            bus_options="    full_duplex: true",
            microphone=_DUPLEX_MICROPHONE,
        )
        .replace("    id: spk\n", id_line)
        .replace("speaker: spk", speaker_ref)
    )
    CORE.config_path = path

    assert read_config({}) is None
    assert (
        f"because {speaker} is on a 'full_duplex' I2S bus (fixed at 16000 Hz, 1 channel)"
        in capsys.readouterr().out
    )
