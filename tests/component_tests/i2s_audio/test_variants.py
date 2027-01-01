"""Tests for the per-variant limits of i2s_audio: port count, PDM support and the highest sample rate."""

from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components import i2s_audio
from esphome.components.esp32 import KEY_ENGINEERING_SAMPLE, KEY_VARIANT
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32H2,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
)
from esphome.components.i2s_audio import (
    CONF_MCLK_MULTIPLE,
    CONF_USE_APLL,
    microphone,
    speaker,
)
from esphome.config import read_config
from esphome.const import CONF_ID, PlatformFramework
from esphome.core import CORE, ID
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

CONF_FULL_DUPLEX = i2s_audio.CONF_FULL_DUPLEX


def _set_variant(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    buses: int,
    engineering_sample: bool = False,
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={
            KEY_VARIANT: variant,
            KEY_ENGINEERING_SAMPLE: engineering_sample,
        },
        full_config={
            i2s_audio.DOMAIN: [
                {CONF_ID: ID(f"bus_{n}"), CONF_FULL_DUPLEX: False} for n in range(buses)
            ]
        },
    )


def test_esp32s31_has_two_i2s_ports(set_core_config: SetCoreConfigCallable) -> None:
    _set_variant(set_core_config, VARIANT_ESP32S31, buses=2)
    i2s_audio._final_validate({})


def test_esp32s31_rejects_a_third_bus(set_core_config: SetCoreConfigCallable) -> None:
    _set_variant(set_core_config, VARIANT_ESP32S31, buses=3)
    with pytest.raises(cv.Invalid, match="Only 2 I2S audio ports"):
        i2s_audio._final_validate({})


def _pdm_microphone(pdm: bool) -> ConfigType:
    return {
        microphone.CONF_ADC_TYPE: "external",
        microphone.CONF_PDM: pdm,
    }


def test_esp32s31_supports_pdm_microphones(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_variant(set_core_config, VARIANT_ESP32S31, buses=1)
    microphone._validate_esp32_variant(_pdm_microphone(True))


@pytest.mark.parametrize("variant", [VARIANT_ESP32S2, VARIANT_ESP32C3])
def test_pdm_rejected_where_the_soc_has_none(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    _set_variant(set_core_config, variant, buses=1)
    with pytest.raises(cv.Invalid, match="does not support PDM"):
        microphone._validate_esp32_variant(_pdm_microphone(True))
    microphone._validate_esp32_variant(_pdm_microphone(False))


@pytest.mark.parametrize(
    ("variant", "engineering_sample", "use_apll", "mclk_multiple", "max_sample_rate"),
    [
        pytest.param(VARIANT_ESP32S3, False, False, 256, 192000, id="s3-256"),
        # 192 kHz x 512 is 98.3 MHz, above 160 MHz / 1.99
        pytest.param(VARIANT_ESP32S3, False, False, 512, 157035, id="s3-512"),
        # use_apll does nothing on the ESP32-S3
        pytest.param(
            VARIANT_ESP32S3, False, True, 512, 157035, id="s3-512-apll-ignored"
        ),
        pytest.param(VARIANT_ESP32, False, True, 256, 192000, id="esp32-apll-256"),
        # The APLL runs at twice MCLK, up to 125 MHz
        pytest.param(VARIANT_ESP32, False, True, 384, 162760, id="esp32-apll-384"),
        # 96 MHz source clock
        pytest.param(VARIANT_ESP32H2, False, False, 256, 188442, id="h2-256"),
        # 40 MHz crystal without the APLL
        pytest.param(VARIANT_ESP32S31, False, False, 128, 157035, id="s31-128"),
        pytest.param(VARIANT_ESP32S31, False, False, 256, 78517, id="s31-256"),
        pytest.param(VARIANT_ESP32S31, False, False, 384, 52345, id="s31-384"),
        pytest.param(VARIANT_ESP32S31, False, False, 512, 39258, id="s31-512"),
        pytest.param(VARIANT_ESP32S31, False, True, 128, 192000, id="s31-apll-128"),
        pytest.param(VARIANT_ESP32S31, False, True, 256, 192000, id="s31-apll-256"),
        pytest.param(VARIANT_ESP32S31, False, True, 384, 162760, id="s31-apll-384"),
        pytest.param(VARIANT_ESP32S31, False, True, 512, 122070, id="s31-apll-512"),
        # Production silicon (rev3) clocks I2S from the 160 MHz PLL
        pytest.param(VARIANT_ESP32P4, False, False, 256, 192000, id="p4-rev3-256"),
        pytest.param(VARIANT_ESP32P4, False, False, 512, 157035, id="p4-rev3-512"),
        # Engineering samples (pre-rev3) fall back to the 40 MHz crystal
        pytest.param(VARIANT_ESP32P4, True, False, 256, 78517, id="p4-es-256"),
        pytest.param(VARIANT_ESP32P4, True, False, 512, 39258, id="p4-es-512"),
        # The APLL is there on both
        pytest.param(VARIANT_ESP32P4, True, True, 256, 192000, id="p4-es-apll-256"),
        pytest.param(VARIANT_ESP32P4, True, True, 512, 122070, id="p4-es-apll-512"),
    ],
)
def test_primary_max_sample_rate_follows_the_clock(
    set_core_config: SetCoreConfigCallable,
    variant: str,
    engineering_sample: bool,
    use_apll: bool,
    mclk_multiple: int,
    max_sample_rate: int,
) -> None:
    _set_variant(set_core_config, variant, 1, engineering_sample)
    config = {CONF_USE_APLL: use_apll, CONF_MCLK_MULTIPLE: mclk_multiple}
    assert speaker._max_primary_sample_rate(config) == max_sample_rate


_FULL_DUPLEX_CONFIG = """
esphome:
  name: test

esp32:
  variant: esp32s3
  framework:
    type: esp-idf

i2s_audio:
  i2s_lrclk_pin: 4
  i2s_bclk_pin: 5
  full_duplex: {full_duplex}

speaker:
  - platform: i2s_audio
    i2s_dout_pin: 6
    dac_type: external
    channel: stereo
    bits_per_sample: 32bit
    mclk_multiple: 512
    sample_rate: {sample_rate}

microphone:
  - platform: i2s_audio
    i2s_din_pin: 7
    adc_type: external
    channel: stereo
    bits_per_sample: 32bit
    mclk_multiple: 512
    sample_rate: {sample_rate}
"""


def _read_yaml(tmp_path: Path, text: str) -> ConfigType | None:
    path = tmp_path / "test.yaml"
    path.write_text(text)
    CORE.config_path = path
    return read_config({})


def _read_full_duplex_config(
    tmp_path: Path, full_duplex: bool, sample_rate: int
) -> ConfigType | None:
    return _read_yaml(
        tmp_path,
        _FULL_DUPLEX_CONFIG.format(
            full_duplex=str(full_duplex).lower(), sample_rate=sample_rate
        ),
    )


@pytest.mark.parametrize(
    ("full_duplex", "sample_rate"),
    [
        # Without full duplex the bus runs at the stream's rate, so the configured rate is not clocked
        pytest.param(False, 192000, id="not-full-duplex"),
        pytest.param(True, 157035, id="full-duplex-at-the-limit"),
    ],
)
def test_configured_rate_accepted(
    tmp_path: Path, full_duplex: bool, sample_rate: int
) -> None:
    assert _read_full_duplex_config(tmp_path, full_duplex, sample_rate) is not None


def test_full_duplex_rate_above_the_clock_limit_rejected(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """192 kHz x 512 is 98.3 MHz, above what the ESP32-S3's 160 MHz source can divide down to."""
    assert _read_full_duplex_config(tmp_path, True, 192000) is None
    assert (
        "On a 'full_duplex' bus the I2S clock runs at the configured sample rate, which can be at most "
        "157035 Hz with mclk_multiple 512 on this chip"
    ) in capsys.readouterr().out


_MIXER_INTO_MONO_SPEAKER_CONFIG = """
esphome:
  name: test

esp32:
  variant: esp32s3
  framework:
    type: esp-idf

i2s_audio:
  i2s_lrclk_pin: 4
  i2s_bclk_pin: 5
  full_duplex: {full_duplex}

speaker:
  - platform: i2s_audio
    id: box_speaker
    i2s_dout_pin: 6
    dac_type: external
    channel: left
    bits_per_sample: 16bit
    sample_rate: 48000
  - platform: mixer
    output_speaker: box_speaker
    num_channels: 2
    source_speakers:
      - id: mixer_input_1
      - id: mixer_input_2

microphone:
  - platform: i2s_audio
    i2s_din_pin: 7
    adc_type: external
    channel: left
    bits_per_sample: 16bit
    sample_rate: 48000
"""


def _read_mixer_config(tmp_path: Path, full_duplex: bool) -> ConfigType | None:
    return _read_yaml(
        tmp_path,
        _MIXER_INTO_MONO_SPEAKER_CONFIG.format(full_duplex=str(full_duplex).lower()),
    )


def test_stereo_mixer_into_mono_speaker_accepted_without_full_duplex(
    tmp_path: Path,
) -> None:
    """Without full duplex the speaker reconfigures the bus to the stream's channel count."""
    assert _read_mixer_config(tmp_path, False) is not None


def test_stereo_mixer_into_full_duplex_mono_speaker_names_the_bus(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """The error says the limit comes from the full duplex bus, not from the speaker's hardware."""
    assert _read_mixer_config(tmp_path, True) is None
    assert (
        "The num_channels value must be at most 1 because speaker 'box_speaker' is on a 'full_duplex' I2S bus "
        "(fixed at 48000 Hz, 1 channel)"
    ) in capsys.readouterr().out
