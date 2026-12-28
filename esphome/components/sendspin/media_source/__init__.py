import logging

from esphome import automation
import esphome.codegen as cg
from esphome.components import media_source, psram
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_BUFFER_SIZE,
    CONF_ID,
    CONF_SAMPLE_RATE,
    CONF_TASK_STACK_IN_PSRAM,
)
from esphome.types import ConfigType

from .. import (
    CODEC_FLAC,
    CODEC_OPUS,
    CODEC_PCM,
    CODECS,
    CONF_CHANNELS,
    CONF_CODECS,
    CONF_DECODE_MEMORY,
    CONF_FIXED_DELAY,
    CONF_FORMATS,
    CONF_INITIAL_STATIC_DELAY,
    CONF_SENDSPIN_ID,
    DEFAULT_CHANNELS,
    DEFAULT_CODECS,
    MEMORY_LOCATIONS,
    OPUS_SAMPLE_RATE,
    SendspinHub,
    register_player_config,
    request_controller_support,
    sendspin_ns,
)

_LOGGER = logging.getLogger(__name__)
AUTO_LOAD = ["audio"]
CODEOWNERS = ["@kahrendt"]

CONF_STATIC_DELAY_ADJUSTABLE = "static_delay_adjustable"

# Added to the speaker_source error when the default format does not fit the pipeline speaker
_DEFAULT_FORMATS_HINT = (
    f"This is sendspin's default format, as '{CONF_FORMATS}' is not set. Set '{CONF_FORMATS}' "
    "to rates the speaker supports, for example "
    f"'{CONF_FORMATS}: [{{{CONF_SAMPLE_RATE}: 44100, {CONF_BITS_PER_SAMPLE}: 16}}]'."
)

# Added to the speaker_source error when a channel count does not fit the pipeline speaker
_CHANNELS_HINT = (
    f"'{CONF_CHANNELS}' lists the channel counts sendspin may send; set it to the ones the speaker "
    f"supports, here '{CONF_CHANNELS}: {{channels}}'."
)

# Shared by the formats entries and the deprecated top-level keys
_SAMPLE_RATE = cv.int_range(min=16000, max=192000)
_BITS_PER_SAMPLE = cv.one_of(16, 24, int=True)


SendspinMediaSource = sendspin_ns.class_(
    "SendspinMediaSource",
    cg.Component,
    media_source.MediaSource,
)


def _migrate_formats(config: ConfigType) -> ConfigType:
    """Convert the deprecated top-level sample_rate/bits_per_sample to a formats list and register it."""
    has_old = CONF_SAMPLE_RATE in config or CONF_BITS_PER_SAMPLE in config
    # A rate the user did not write needs a hint to set formats when the speaker cannot play it
    default_rate = CONF_FORMATS not in config and CONF_SAMPLE_RATE not in config
    if CONF_FORMATS in config:
        if has_old:
            raise cv.Invalid(
                f"Cannot use both '{CONF_FORMATS}' and the old '{CONF_SAMPLE_RATE}'/"
                f"'{CONF_BITS_PER_SAMPLE}' keys",
                path=[CONF_FORMATS],
            )
    else:
        # Remove before 2027.7.0
        if has_old:
            _LOGGER.warning(
                "'%s' and '%s' are deprecated, use '%s' instead. Removed in 2027.7.0",
                CONF_SAMPLE_RATE,
                CONF_BITS_PER_SAMPLE,
                CONF_FORMATS,
            )
        config[CONF_FORMATS] = [
            {
                CONF_SAMPLE_RATE: config.pop(CONF_SAMPLE_RATE, 48000),
                CONF_BITS_PER_SAMPLE: config.pop(CONF_BITS_PER_SAMPLE, 16),
            }
        ]

    if fit_channels := CONF_CHANNELS not in config:
        config[CONF_CHANNELS] = list(DEFAULT_CHANNELS)

    formats = config[CONF_FORMATS]
    if len({(f[CONF_SAMPLE_RATE], f[CONF_BITS_PER_SAMPLE]) for f in formats}) != len(
        formats
    ):
        raise cv.Invalid(f"Duplicate entry in '{CONF_FORMATS}'", path=[CONF_FORMATS])
    media_source.register_advertised_formats(
        config[CONF_ID],
        media_source.AdvertisedFormats(
            formats=[(f[CONF_SAMPLE_RATE], f[CONF_BITS_PER_SAMPLE]) for f in formats],
            # The same list as the player config, so a speaker_source fitting the default narrows both
            channels=config[CONF_CHANNELS],
            hint=_DEFAULT_FORMATS_HINT if default_rate else None,
            channels_hint=_CHANNELS_HINT,
            fit_channels=fit_channels,
        ),
    )
    return config


def _resolve_codecs(config: ConfigType) -> ConfigType:
    """Validate the codec preference list, filling in the default when it is not set."""
    sample_rates = [f[CONF_SAMPLE_RATE] for f in config[CONF_FORMATS]]
    if (codecs := config.get(CONF_CODECS)) is None:
        config[CONF_CODECS] = [
            codec
            for codec in DEFAULT_CODECS
            if codec != CODEC_OPUS or OPUS_SAMPLE_RATE in sample_rates
        ]
        return config

    if len(set(codecs)) != len(codecs):
        raise cv.Invalid("Each codec may only be listed once", path=[CONF_CODECS])
    if CODEC_OPUS in codecs and OPUS_SAMPLE_RATE not in sample_rates:
        raise cv.Invalid(
            f"Codec '{CODEC_OPUS}' requires an entry in '{CONF_FORMATS}' with a "
            f"{CONF_SAMPLE_RATE} of {OPUS_SAMPLE_RATE}",
            path=[CONF_CODECS],
        )
    if CODEC_FLAC not in codecs and CODEC_PCM not in codecs:
        raise cv.Invalid(
            f"Codecs must include '{CODEC_FLAC}' or '{CODEC_PCM}'",
            path=[CONF_CODECS],
        )
    return config


def _register(config: ConfigType) -> ConfigType:
    request_controller_support()
    register_player_config(
        {
            CONF_CODECS: config[CONF_CODECS],
            CONF_FORMATS: config[CONF_FORMATS],
            CONF_CHANNELS: config[CONF_CHANNELS],
            CONF_BUFFER_SIZE: config[CONF_BUFFER_SIZE],
            CONF_INITIAL_STATIC_DELAY: config[CONF_INITIAL_STATIC_DELAY],
            CONF_FIXED_DELAY: config[CONF_FIXED_DELAY],
            CONF_TASK_STACK_IN_PSRAM: config.get(CONF_TASK_STACK_IN_PSRAM, False),
            CONF_DECODE_MEMORY: config.get(CONF_DECODE_MEMORY),
        }
    )
    return config


CONFIG_SCHEMA = cv.All(
    media_source.media_source_schema(
        SendspinMediaSource,
    ).extend(
        {
            cv.GenerateID(CONF_SENDSPIN_ID): cv.use_id(SendspinHub),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_BUFFER_SIZE, default=1000000): cv.int_range(min=25000),
            cv.Optional(CONF_INITIAL_STATIC_DELAY, default="0ms"): cv.time_period_range(
                cv.positive_time_period_milliseconds, max="5000ms"
            ),
            cv.Optional(CONF_STATIC_DELAY_ADJUSTABLE, default=True): cv.boolean,
            cv.Optional(CONF_FIXED_DELAY, default="0us"): cv.time_period_range(
                cv.positive_time_period_microseconds, max="10000us"
            ),
            cv.Optional(CONF_SAMPLE_RATE): _SAMPLE_RATE,
            cv.Optional(CONF_BITS_PER_SAMPLE): _BITS_PER_SAMPLE,
            cv.Optional(CONF_FORMATS): cv.All(
                cv.ensure_list(
                    cv.Schema(
                        {
                            cv.Required(CONF_SAMPLE_RATE): _SAMPLE_RATE,
                            cv.Required(CONF_BITS_PER_SAMPLE): _BITS_PER_SAMPLE,
                        }
                    )
                ),
                cv.Length(min=1),
            ),
            cv.Optional(CONF_DECODE_MEMORY): cv.one_of(*MEMORY_LOCATIONS, lower=True),
            cv.Optional(CONF_CODECS): cv.All(
                cv.ensure_list(cv.enum(CODECS, lower=True)), cv.Length(min=1)
            ),
            # Without it, DEFAULT_CHANNELS less the counts the speaker_source speaker cannot play
            cv.Optional(CONF_CHANNELS): cv.All(
                cv.ensure_list(cv.one_of(1, 2, int=True)),
                cv.Length(min=1),
                cv.Unique(),
            ),
        }
    ),
    cv.only_on_esp32,
    _migrate_formats,
    _resolve_codecs,
    _register,
)


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    await media_source.register_media_source(var, config)

    sendspin_hub = await cg.get_variable(config[CONF_SENDSPIN_ID])
    await cg.register_parented(var, sendspin_hub)

    cg.add(sendspin_hub.set_listener(var))

    cg.add(var.set_static_delay_adjustable(config[CONF_STATIC_DELAY_ADJUSTABLE]))


SENDSPIN_MEDIA_SOURCE_ACTION_SCHEMA = automation.maybe_simple_id(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(SendspinMediaSource),
        }
    )
)

for _name, _call in (
    (
        "sendspin.media_source.enable_static_delay_adjustment",
        "set_static_delay_adjustable(true)",
    ),
    (
        "sendspin.media_source.disable_static_delay_adjustment",
        "set_static_delay_adjustable(false)",
    ),
):
    automation.register_apply_action(
        _name, SENDSPIN_MEDIA_SOURCE_ACTION_SCHEMA, automation.ApplyCall(_call)
    )
