from typing import Any

import esphome.codegen as cg
from esphome.components import audio, speaker
import esphome.config_validation as cv
from esphome.const import (
    CONF_AUDIO_DAC,
    CONF_BITS_PER_SAMPLE,
    CONF_ID,
    CONF_MEASUREMENT_DURATION,
    CONF_NUM_CHANNELS,
    CONF_OUTPUT_SPEAKER,
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    PLATFORM_ESP32,
)
from esphome.core import CORE, ID
from esphome.core.entity_helpers import inherit_property_from
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_SPEAKER_LEVEL_ID, DOMAIN, SpeakerLevel, speaker_level_ns

AUTO_LOAD = ["audio"]

LevelWindow = speaker_level_ns.struct("LevelWindow")

# Audio that can be between play() and the DAC: the output speakers' buffers, with room to spare
MAX_QUEUED_AUDIO_MS = 2000

_STREAM_LIMITS = (
    audio.CONF_MIN_BITS_PER_SAMPLE,
    audio.CONF_MAX_BITS_PER_SAMPLE,
    audio.CONF_MIN_CHANNELS,
    audio.CONF_MAX_CHANNELS,
    audio.CONF_MIN_SAMPLE_RATE,
    audio.CONF_MAX_SAMPLE_RATE,
)


def _numeric_bits(value: Any, config: ConfigType) -> int | None:
    # A resampler in passthrough mode picks its bit depth at run time, so there is no number to inherit
    return value if isinstance(value, int) else None


def _output_stream_limits(output_id: ID) -> ConfigType:
    """The stream limits of the first speaker past any chain of speaker_level speakers."""
    fconf = fv.full_config.get()
    seen: set[ID] = set()
    while output_id not in seen:
        seen.add(output_id)
        output = fv.get_declaring_config(output_id, fconf)
        if output.get(CONF_PLATFORM) != DOMAIN:
            return {key: output[key] for key in _STREAM_LIMITS if key in output}
        output_id = output[CONF_OUTPUT_SPEAKER]
    raise cv.Invalid(
        f"The {CONF_OUTPUT_SPEAKER} of the speaker_level speakers form a loop",
        path=[CONF_OUTPUT_SPEAKER],
    )


def _validate_audio_compatibility(config: ConfigType) -> None:
    # Audio passes through unchanged, so a speaker feeding this one must suit the output speaker
    declaring = fv.get_declaring_config(config[CONF_ID])
    for key, value in _output_stream_limits(config[CONF_OUTPUT_SPEAKER]).items():
        declaring.setdefault(key, value)

    def defined(key: str) -> Any:
        value = declaring.get(key)
        return cv.UNDEFINED if value is None else value

    audio.final_validate_audio_schema(
        "speaker_level",
        audio_device=CONF_OUTPUT_SPEAKER,
        bits_per_sample=defined(CONF_BITS_PER_SAMPLE),
        channels=defined(CONF_NUM_CHANNELS),
        sample_rate=defined(CONF_SAMPLE_RATE),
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
            # Volume and mute are passed on to the output speaker, which controls its own audio dac
            cv.Optional(CONF_AUDIO_DAC): cv.invalid(
                f"Set {CONF_AUDIO_DAC} on the output speaker instead"
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
)


# The inherit_property_from validators sit at the top level, so a speaker that inherits from this one
# can follow the chain to the output speaker whichever is validated first
FINAL_VALIDATE_SCHEMA = cv.All(
    inherit_property_from(CONF_BITS_PER_SAMPLE, CONF_OUTPUT_SPEAKER, _numeric_bits),
    inherit_property_from(CONF_NUM_CHANNELS, CONF_OUTPUT_SPEAKER),
    inherit_property_from(CONF_SAMPLE_RATE, CONF_OUTPUT_SPEAKER),
    _validate_audio_compatibility,
)


def _has_sensors(speaker_id: ID) -> bool:
    return any(
        conf.get(CONF_PLATFORM) == DOMAIN and conf[CONF_SPEAKER_LEVEL_ID] == speaker_id
        for conf in CORE.config.get("sensor", [])
    )


async def to_code(config: ConfigType) -> None:
    output = await cg.get_variable(config[CONF_OUTPUT_SPEAKER])
    var = cg.new_Pvariable(config[CONF_ID], output)
    await cg.register_component(var, config)
    await speaker.register_speaker(var, config)

    duration = config[CONF_MEASUREMENT_DURATION]
    cg.add(var.set_measurement_duration(duration))
    if _has_sensors(config[CONF_ID]):
        count = MAX_QUEUED_AUDIO_MS // duration.total_milliseconds + 2
        cg.add(
            var.set_window_storage(
                cg.static_storage(config[CONF_ID], LevelWindow, count)
            )
        )
