import math

from esphome import pins
import esphome.codegen as cg
from esphome.components import audio, esp32, speaker
from esphome.components.const import CONF_KEEP_ALIVE
from esphome.components.esp32.const import (
    VARIANT_ESP32,
    VARIANT_ESP32H2,
    VARIANT_ESP32H4,
    VARIANT_ESP32H21,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S31,
)
from esphome.components.microphone import DOMAIN as MICROPHONE_DOMAIN
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_BUFFER_DURATION,
    CONF_CHANNEL,
    CONF_ID,
    CONF_MODE,
    CONF_NEVER,
    CONF_NUM_CHANNELS,
    CONF_SAMPLE_RATE,
    CONF_TIMEOUT,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_FULL_DUPLEX,
    CONF_I2S_AUDIO_ID,
    CONF_I2S_COMM_FMT,
    CONF_I2S_DOUT_PIN,
    CONF_I2S_MODE,
    CONF_LEFT,
    CONF_MCLK_MULTIPLE,
    CONF_MONO,
    CONF_PRIMARY,
    CONF_RIGHT,
    CONF_SPDIF_MODE,
    CONF_STEREO,
    CONF_USE_APLL,
    I2SAudioOut,
    add_speaker_dma_defines,
    bus_is_full_duplex,
    bus_is_shared,
    i2s_audio_component_schema,
    i2s_audio_ns,
    register_i2s_audio_component,
    validate_mclk_divisible_by_3,
)

AUTO_LOAD = ["audio"]
CODEOWNERS = ["@jesserockz", "@kahrendt"]
DEPENDENCIES = ["i2s_audio"]

I2SAudioSpeakerBase = i2s_audio_ns.class_(
    "I2SAudioSpeakerBase", cg.Component, speaker.Speaker, I2SAudioOut
)
I2SAudioSpeaker = i2s_audio_ns.class_("I2SAudioSpeaker", I2SAudioSpeakerBase)

CONF_DAC_TYPE = "dac_type"

I2SAudioSpeakerBase = i2s_audio_ns.class_(
    "I2SAudioSpeakerBase", cg.Component, speaker.Speaker, I2SAudioOut
)
I2SAudioSpeaker = i2s_audio_ns.class_("I2SAudioSpeaker", I2SAudioSpeakerBase)
I2SAudioSpeakerSPDIF = i2s_audio_ns.class_("I2SAudioSpeakerSPDIF", I2SAudioSpeakerBase)

I2SCommFmt = i2s_audio_ns.enum("I2SCommFmt", is_class=True)

I2SCommFmt = i2s_audio_ns.enum("I2SCommFmt", is_class=True)

i2s_dac_mode_t = cg.global_ns.enum("i2s_dac_mode_t")
INTERNAL_DAC_OPTIONS = {
    CONF_LEFT: i2s_dac_mode_t.I2S_DAC_CHANNEL_LEFT_EN,
    CONF_RIGHT: i2s_dac_mode_t.I2S_DAC_CHANNEL_RIGHT_EN,
    CONF_STEREO: i2s_dac_mode_t.I2S_DAC_CHANNEL_BOTH_EN,
}

i2s_comm_format_t = cg.global_ns.enum("i2s_comm_format_t")
I2C_COMM_FMT_OPTIONS = i2s_comm_format_t.options(
    "stand_i2s",
    "stand_msb",
    "stand_pcm_short",
    "stand_pcm_long",
    "stand_max",
    "i2s_msb",
    "i2s_lsb",
    "pcm",
    "pcm_short",
    "pcm_long",
    prefix="I2S_COMM_FORMAT_",
)

INTERNAL_DAC_VARIANTS = [esp32.VARIANT_ESP32]


def _set_num_channels_from_config(config: ConfigType) -> ConfigType:
    if config[CONF_CHANNEL] in (CONF_MONO, CONF_LEFT, CONF_RIGHT):
        config[CONF_NUM_CHANNELS] = 1
    else:
        config[CONF_NUM_CHANNELS] = 2

    return config


# The variants whose I2S can run from the APLL; elsewhere use_apll is ignored (see get_clock_source_)
_APLL_VARIANTS = (VARIANT_ESP32, VARIANT_ESP32S2, VARIANT_ESP32P4, VARIANT_ESP32S31)
_XTAL_HZ = 40_000_000
# The default I2S source clock where it is not 160 MHz: the 96 MHz PLL, or the 40 MHz crystal on the ESP32-S31
_DEFAULT_SOURCE_HZ = {
    VARIANT_ESP32H2: 96_000_000,
    VARIANT_ESP32H4: 96_000_000,
    VARIANT_ESP32H21: 96_000_000,
    VARIANT_ESP32S31: _XTAL_HZ,
}
_APLL_MAX_HZ = 125_000_000


def _primary_clock_limit(config: ConfigType) -> int:
    """The highest sample rate ESP-IDF can clock with the configured mclk_multiple.

    MCLK is the sample rate times mclk_multiple. ESP-IDF needs the source clock above 1.99 times MCLK, and runs the
    APLL at twice MCLK, up to 125 MHz. ESP32-P4 engineering samples (pre-rev3) have no 160 MHz PLL for I2S, so
    without the APLL they run from the 40 MHz crystal.
    """
    variant = esp32.get_esp32_variant()
    multiple = config[CONF_MCLK_MULTIPLE]
    if config[CONF_USE_APLL] and variant in _APLL_VARIANTS:
        return _APLL_MAX_HZ // (2 * multiple)
    # Only the ESP32-P4 accepts engineering_sample
    source_hz = (
        _XTAL_HZ
        if esp32.is_engineering_sample()
        else _DEFAULT_SOURCE_HZ.get(variant, 160_000_000)
    )
    return math.ceil(source_hz / (1.99 * multiple)) - 1


def _max_primary_sample_rate(config: ConfigType) -> int:
    """The highest stream sample rate a primary speaker accepts: the clock limit, capped at 192 kHz."""
    return min(192000, _primary_clock_limit(config))


def _set_stream_limits(config: ConfigType) -> ConfigType:
    if config.get(CONF_SPDIF_MODE, False):
        # SPDIF mode: 16/24/32-bit audio and stereo at configured sample rate
        audio.set_stream_limits(
            min_bits_per_sample=16,
            max_bits_per_sample=32,
            min_channels=2,
            max_channels=2,
            min_sample_rate=config.get(CONF_SAMPLE_RATE),
            max_sample_rate=config.get(CONF_SAMPLE_RATE),
        )(config)
        return config

    # The configured bits per sample sets the I2S slot width, but the speaker converts streams of other widths
    # before clocking them out (see start_i2s_driver), widening them on the original ESP32. Advertise 8- to 32-bit
    # so those streams are accepted rather than forcing an upstream conversion.
    min_bits_per_sample = 8
    max_bits_per_sample = 32
    audio.register_stream_limits_resolver(config[CONF_ID], _full_duplex_stream_limits)

    if config[CONF_I2S_MODE] == CONF_PRIMARY:
        # Primary mode can reconfigure the bus to the incoming sample rate and channel count.
        audio.set_stream_limits(
            min_bits_per_sample=min_bits_per_sample,
            max_bits_per_sample=max_bits_per_sample,
            min_channels=1,
            max_channels=2,
            min_sample_rate=16000,
            max_sample_rate=_max_primary_sample_rate(config),
        )(config)
    else:
        # Secondary mode has unmodifiable min/max sample rates
        audio.set_stream_limits(
            min_bits_per_sample=min_bits_per_sample,
            max_bits_per_sample=max_bits_per_sample,
            min_channels=1,
            max_channels=2,
            min_sample_rate=config.get(CONF_SAMPLE_RATE),
            max_sample_rate=config.get(CONF_SAMPLE_RATE),
        )(config)

    return config


def _full_duplex_stream_limits(config: ConfigType) -> tuple[ConfigType, str] | None:
    """On a full duplex bus the stream must have the configured rate and channel count, which clock the bus."""
    if not bus_is_full_duplex(config[CONF_I2S_AUDIO_ID]):
        return None
    sample_rate = config[CONF_SAMPLE_RATE]
    channels = config[CONF_NUM_CHANNELS]
    # A generated id is not in the user's config, so name the speaker only by an id they wrote
    device = (
        f"speaker '{config[CONF_ID]}'"
        if config[CONF_ID].is_manual
        else "the i2s_audio speaker"
    )
    reason = (
        f"{device} is on a '{CONF_FULL_DUPLEX}' I2S bus (fixed at {sample_rate} Hz, "
        f"{channels} channel{'s' if channels > 1 else ''})"
    )
    return (
        {
            **config,
            audio.CONF_MIN_SAMPLE_RATE: sample_rate,
            audio.CONF_MAX_SAMPLE_RATE: sample_rate,
            audio.CONF_MIN_CHANNELS: channels,
            audio.CONF_MAX_CHANNELS: channels,
        },
        reason,
    )


def _select_speaker_class(config: ConfigType) -> ConfigType:
    """Override ID type when SPDIF mode is enabled."""
    if config.get(CONF_SPDIF_MODE, False):
        config[CONF_ID].type = I2SAudioSpeakerSPDIF
    return config


def _validate_esp32_variant(config: ConfigType) -> ConfigType:
    variant = esp32.get_esp32_variant()
    if config[CONF_DAC_TYPE] == "internal":
        if variant not in INTERNAL_DAC_VARIANTS:
            raise cv.Invalid(f"{variant} does not have an internal DAC")
    elif variant == esp32.VARIANT_ESP32 and config[CONF_BITS_PER_SAMPLE] == 8:
        # An 8-bit slot is rejected on the original ESP32: no known DAC needs one, and it is untested there.
        # 8-bit streams still work; they are widened to the 16- or 32-bit slot (see start_i2s_driver).
        raise cv.Invalid(
            f"{CONF_BITS_PER_SAMPLE} cannot be 8bit on the original ESP32",
            path=[CONF_BITS_PER_SAMPLE],
        )
    return config


BASE_SCHEMA = (
    speaker.SPEAKER_SCHEMA.extend(
        i2s_audio_component_schema(
            I2SAudioSpeaker,
            default_sample_rate=16000,
            default_channel=CONF_MONO,
            default_bits_per_sample="16bit",
        )
    )
    .extend(
        {
            cv.Optional(
                CONF_BUFFER_DURATION, default="500ms"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_TIMEOUT, default="500ms"): cv.Any(
                cv.positive_time_period_milliseconds,
                cv.one_of(CONF_NEVER, lower=True),
            ),
            cv.Optional(CONF_KEEP_ALIVE, default=False): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {
            "internal": BASE_SCHEMA.extend(
                {
                    cv.Required(CONF_MODE): cv.enum(INTERNAL_DAC_OPTIONS, lower=True),
                }
            ),
            "external": BASE_SCHEMA.extend(
                {
                    cv.Required(
                        CONF_I2S_DOUT_PIN
                    ): pins.internal_gpio_output_pin_number,
                    cv.Optional(CONF_I2S_COMM_FMT, default="stand_i2s"): cv.one_of(
                        *I2C_COMM_FMT_OPTIONS, lower=True
                    ),
                    cv.Optional(CONF_SPDIF_MODE, default=False): cv.boolean,
                }
            ),
        },
        key=CONF_DAC_TYPE,
    ),
    _validate_esp32_variant,
    _set_num_channels_from_config,
    _set_stream_limits,
    _select_speaker_class,
    validate_mclk_divisible_by_3,
)


def _final_validate(config: ConfigType) -> None:
    if config[CONF_DAC_TYPE] == "internal":
        raise cv.Invalid(
            "Internal DAC is no longer supported. Use an external I2S DAC instead."
        )
    if config[CONF_I2S_COMM_FMT] == "stand_max":
        raise cv.Invalid("I2S standard max format is no longer supported.")

    if config.get(CONF_SPDIF_MODE, False):
        # SPDIF mode specific validations
        if config[CONF_SAMPLE_RATE] not in [44100, 48000]:
            raise cv.Invalid(
                "SPDIF mode only supports 44100 Hz or 48000 Hz sample rates"
            )
        if config[CONF_CHANNEL] != CONF_STEREO:
            raise cv.Invalid("SPDIF mode only supports stereo channel configuration")
        if not config[CONF_USE_APLL]:
            raise cv.Invalid(
                "SPDIF mode requires 'use_apll: true' for accurate clock generation"
            )
        if config[CONF_I2S_MODE] != CONF_PRIMARY:
            raise cv.Invalid("SPDIF mode requires 'i2s_mode: primary'")
        if config[CONF_I2S_COMM_FMT] != "stand_i2s":
            raise cv.Invalid("SPDIF mode requires 'i2s_comm_fmt: stand_i2s'")
        if config[CONF_MCLK_MULTIPLE] != 256:
            raise cv.Invalid("SPDIF mode requires 'mclk_multiple: 256'")
        if config[CONF_KEEP_ALIVE]:
            raise cv.Invalid("SPDIF mode does not support 'keep_alive'")

    if (
        config[CONF_I2S_MODE] == CONF_PRIMARY
        and bus_is_full_duplex(config[CONF_I2S_AUDIO_ID])
        and config[CONF_SAMPLE_RATE] > (limit := _primary_clock_limit(config))
    ):
        # A full duplex bus is clocked at the configured rate; elsewhere the stream's rate is used
        raise cv.Invalid(
            f"On a '{CONF_FULL_DUPLEX}' bus the I2S clock runs at the configured sample rate, which can be "
            f"at most {limit} Hz with mclk_multiple {config[CONF_MCLK_MULTIPLE]} on this chip",
            path=[CONF_SAMPLE_RATE],
        )

    if config[CONF_KEEP_ALIVE]:
        # A kept channel holds the port between sessions, so nothing else may share the bus
        bus = config[CONF_I2S_AUDIO_ID]
        full_config = fv.full_config.get()
        on_bus = sum(
            1
            for domain in (speaker.DOMAIN, MICROPHONE_DOMAIN)
            for entry in full_config.get(domain, [])
            if entry.get(CONF_I2S_AUDIO_ID) == bus
        )
        if on_bus > 1:
            raise cv.Invalid(
                "'keep_alive' needs its own I2S bus; another speaker or microphone shares this one"
            )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    await register_i2s_audio_component(var, config)
    await speaker.register_speaker(var, config)

    cg.add(var.set_dout_pin(config[CONF_I2S_DOUT_PIN]))

    is_spdif = config.get(CONF_SPDIF_MODE, False)
    if is_spdif:
        cg.add_define("USE_I2S_AUDIO_SPDIF_MODE")
    else:
        fmt = I2SCommFmt.STANDARD  # equals stand_i2s, stand_pcm_long, i2s_msb, pcm_long
        if config[CONF_I2S_COMM_FMT] in ["stand_msb", "i2s_lsb"]:
            fmt = I2SCommFmt.MSB
        elif config[CONF_I2S_COMM_FMT] in ["stand_pcm_short", "pcm_short", "pcm"]:
            fmt = I2SCommFmt.PCM
        cg.add(var.set_i2s_comm_fmt(fmt))

    add_speaker_dma_defines()

    if config[CONF_TIMEOUT] != CONF_NEVER:
        cg.add(var.set_timeout(config[CONF_TIMEOUT]))
    elif not bus_is_shared(config[CONF_I2S_AUDIO_ID]):
        # Stays running between streams unless the bus is shared
        cg.add(var.set_drain_keeps_running(True))
    cg.add(var.set_buffer_duration(config[CONF_BUFFER_DURATION]))
    if config[CONF_KEEP_ALIVE]:
        cg.add(var.set_keep_alive(True))


# The SPDIF encoder and speaker are fully #ifdef'd on USE_I2S_AUDIO_SPDIF_MODE,
# set only when spdif_mode is enabled.
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        "spdif_encoder.cpp": "USE_I2S_AUDIO_SPDIF_MODE",
        "i2s_audio_spdif.cpp": "USE_I2S_AUDIO_SPDIF_MODE",
    }
)
