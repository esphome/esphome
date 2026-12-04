import esphome.codegen as cg
from esphome.components import audio, speaker
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_ID,
    CONF_MEASUREMENT_DURATION,
    CONF_NUM_CHANNELS,
    CONF_OUTPUT_SPEAKER,
    CONF_SAMPLE_RATE,
    PLATFORM_ESP32,
)
from esphome.core.entity_helpers import inherit_property_from
from esphome.types import ConfigType

from . import SpeakerLevel

AUTO_LOAD = ["audio"]


def _set_stream_limits(config: ConfigType) -> ConfigType:
    # Only the top 16 bits of each sample are measured
    audio.set_stream_limits(min_bits_per_sample=16, max_bits_per_sample=32)(config)
    return config


def _validate_audio_compatibility(config: ConfigType) -> None:
    # Audio passes through unchanged, so this speaker accepts what the output speaker accepts
    for prop in (CONF_BITS_PER_SAMPLE, CONF_NUM_CHANNELS, CONF_SAMPLE_RATE):
        inherit_property_from(prop, CONF_OUTPUT_SPEAKER)(config)

    audio.final_validate_audio_schema(
        "speaker_level",
        audio_device=CONF_OUTPUT_SPEAKER,
        bits_per_sample=config.get(CONF_BITS_PER_SAMPLE, cv.UNDEFINED),
        channels=config.get(CONF_NUM_CHANNELS, cv.UNDEFINED),
        sample_rate=config.get(CONF_SAMPLE_RATE, cv.UNDEFINED),
    )(config)


CONFIG_SCHEMA = cv.All(
    speaker.SPEAKER_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(SpeakerLevel),
            cv.Required(CONF_OUTPUT_SPEAKER): cv.use_id(speaker.Speaker),
            cv.Optional(CONF_MEASUREMENT_DURATION, default="1000ms"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=20),
                    max=cv.TimePeriod(seconds=60),
                ),
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
    _set_stream_limits,
)


FINAL_VALIDATE_SCHEMA = _validate_audio_compatibility


async def to_code(config: ConfigType) -> None:
    output = await cg.get_variable(config[CONF_OUTPUT_SPEAKER])
    var = cg.new_Pvariable(config[CONF_ID], output)
    await cg.register_component(var, config)
    await speaker.register_speaker(var, config)

    cg.add(var.set_measurement_duration(config[CONF_MEASUREMENT_DURATION]))
