"""Validation and code generation tests for the sendspin media_source platform.

These cover the codec preference list, whose rejection branches a compile test
cannot reach, and the advertised audio formats, which a compile test cannot
check: a `test*.yaml` can only assert that a configuration is accepted.
"""

from collections.abc import Callable
from pathlib import Path
import re
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.sendspin import CONF_CODECS, _get_data
from esphome.components.sendspin.media_source import CONFIG_SCHEMA
from esphome.const import PlatformFramework
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

AUDIO_FORMAT_RE = re.compile(
    r"\.codec = sendspin::SendspinCodecFormat::(\w+),\s*"
    r"\.channels = (\d+),\s*"
    r"\.sample_rate = (\d+),\s*"
    r"\.bit_depth = (\d+)"
)


def _media_source_config(
    sample_rate: int = 48000, bits_per_sample: int = 16, **kwargs: Any
) -> ConfigType:
    """Build a minimal valid media source config with one format."""
    return {
        "sendspin_id": "sendspin_hub",
        "formats": [{"sample_rate": sample_rate, "bits_per_sample": bits_per_sample}],
        **kwargs,
    }


def test_default_codecs_at_48_khz(set_core_config: SetCoreConfigCallable) -> None:
    """Every codec is advertised when the sample rate suits all of them."""
    set_core_config(PlatformFramework.ESP32_IDF)

    config = CONFIG_SCHEMA(_media_source_config())

    assert config[CONF_CODECS] == ["flac", "opus", "pcm"]


def test_default_codecs_drop_opus_at_other_rates(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Opus only supports 48 kHz, so it leaves the default list at other rates."""
    set_core_config(PlatformFramework.ESP32_IDF)

    config = CONFIG_SCHEMA(_media_source_config(sample_rate=44100))

    assert config[CONF_CODECS] == ["flac", "pcm"]


def test_configured_order_is_preserved(set_core_config: SetCoreConfigCallable) -> None:
    """The list is a preference order, so it reaches the player role as written."""
    set_core_config(PlatformFramework.ESP32_IDF)

    CONFIG_SCHEMA(_media_source_config(codecs=["pcm", "flac"]))

    assert _get_data().player_config[CONF_CODECS] == ["pcm", "flac"]


def test_empty_codec_list_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """A player with no codecs at all could never be given a stream."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="length of value must be at least 1"):
        CONFIG_SCHEMA(_media_source_config(codecs=[]))


def test_duplicate_codec_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """A repeated codec has no meaning in a preference order."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="may only be listed once"):
        CONFIG_SCHEMA(_media_source_config(codecs=["flac", "flac"]))


def test_unknown_codec_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """Only codecs the player role can decode are accepted."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="Unknown value"):
        CONFIG_SCHEMA(_media_source_config(codecs=["mp3"]))


def test_opus_at_wrong_sample_rate_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Asking for Opus at a rate it cannot handle fails rather than silently
    dropping the stated preference."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(
        cv.Invalid, match="requires an entry in 'formats' with a sample_rate of 48000"
    ):
        CONFIG_SCHEMA(_media_source_config(codecs=["opus"], sample_rate=44100))


def test_opus_only_codec_list_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Every server supports FLAC or PCM, so sendspin-cpp requires one of them."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="must include 'flac' or 'pcm'"):
        CONFIG_SCHEMA(_media_source_config(codecs=["opus"]))


@pytest.mark.parametrize(
    ("config_file", "expected"),
    [
        pytest.param(
            "media_source_defaults.yaml",
            [
                ("FLAC", 2, 48000, 16),
                ("FLAC", 1, 48000, 16),
                ("OPUS", 2, 48000, 16),
                ("OPUS", 1, 48000, 16),
                ("PCM", 2, 48000, 16),
                ("PCM", 1, 48000, 16),
            ],
            id="defaults",
        ),
        pytest.param(
            "media_source_bits_per_sample_24.yaml",
            [
                ("FLAC", 2, 48000, 24),
                ("FLAC", 1, 48000, 24),
                ("OPUS", 2, 48000, 16),
                ("OPUS", 1, 48000, 16),
                ("PCM", 2, 48000, 24),
                ("PCM", 1, 48000, 24),
            ],
            id="24_bit",
        ),
        pytest.param(
            "media_source_multi_format.yaml",
            [
                ("FLAC", 2, 192000, 24),
                ("PCM", 2, 192000, 24),
                ("FLAC", 2, 48000, 24),
                ("OPUS", 2, 48000, 16),
                ("PCM", 2, 48000, 24),
                ("FLAC", 2, 48000, 16),
                ("PCM", 2, 48000, 16),
            ],
            id="multi_format_stereo_only",
        ),
    ],
)
def test_advertised_formats(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    expected: list[tuple[str, int, int, int]],
) -> None:
    """Formats come out in format, codec, channel order. Opus is only advertised at 48 kHz
    and only decoded to 16 bits, so it is listed once per channel count."""
    main_cpp = generate_main(component_config_path(config_file))

    formats = [
        (codec, int(channels), int(sample_rate), int(bit_depth))
        for codec, channels, sample_rate, bit_depth in AUDIO_FORMAT_RE.findall(main_cpp)
    ]
    assert formats == expected


def test_multi_format_opus_in_codec_list(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Opus stays in the codec list when any format is 48 kHz, even if others aren't."""
    set_core_config(PlatformFramework.ESP32_IDF)

    config = CONFIG_SCHEMA(
        {
            "sendspin_id": "sendspin_hub",
            "formats": [
                {"sample_rate": 96000, "bits_per_sample": 24},
                {"sample_rate": 48000, "bits_per_sample": 24},
            ],
        }
    )

    assert config[CONF_CODECS] == ["flac", "opus", "pcm"]


def test_multi_format_no_48k_drops_opus(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """With no 48 kHz format, Opus leaves the default codec list."""
    set_core_config(PlatformFramework.ESP32_IDF)

    config = CONFIG_SCHEMA(
        {
            "sendspin_id": "sendspin_hub",
            "formats": [
                {"sample_rate": 96000, "bits_per_sample": 24},
                {"sample_rate": 44100, "bits_per_sample": 24},
            ],
        }
    )

    assert config[CONF_CODECS] == ["flac", "pcm"]


def test_duplicate_format_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """Identical rate/bits entries in formats are redundant."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="Duplicate entry"):
        CONFIG_SCHEMA(
            {
                "sendspin_id": "sendspin_hub",
                "formats": [
                    {"sample_rate": 48000, "bits_per_sample": 16},
                    {"sample_rate": 48000, "bits_per_sample": 16},
                ],
            }
        )


def test_old_keys_migrate_to_formats(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    """Deprecated top-level sample_rate/bits_per_sample become a single formats entry, with a warning."""
    set_core_config(PlatformFramework.ESP32_IDF)

    config = CONFIG_SCHEMA(
        {
            "sendspin_id": "sendspin_hub",
            "sample_rate": 96000,
            "bits_per_sample": 24,
        }
    )

    assert config["formats"] == [{"sample_rate": 96000, "bits_per_sample": 24}]
    assert "'sample_rate' and 'bits_per_sample' are deprecated" in caplog.text


def test_both_formats_and_old_keys_rejected(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Using the new and old keys together is ambiguous."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="Cannot use both"):
        CONFIG_SCHEMA(
            {
                "sendspin_id": "sendspin_hub",
                "sample_rate": 48000,
                "formats": [{"sample_rate": 48000, "bits_per_sample": 16}],
            }
        )


def test_duplicate_channels_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """A repeated channel count has no meaning in a preference order."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="contains duplicate items"):
        CONFIG_SCHEMA(_media_source_config(channels=[2, 2]))


@pytest.mark.parametrize(
    "config",
    [
        pytest.param(_media_source_config(sample_rate=192001), id="formats"),
        pytest.param(
            {"sendspin_id": "sendspin_hub", "sample_rate": 192001}, id="deprecated_key"
        ),
    ],
)
def test_sample_rate_above_192_khz_rejected(
    set_core_config: SetCoreConfigCallable, config: ConfigType
) -> None:
    """192 kHz is the highest sample rate the media source accepts."""
    set_core_config(PlatformFramework.ESP32_IDF)

    with pytest.raises(cv.Invalid, match="must be at most 192000"):
        CONFIG_SCHEMA(config)
