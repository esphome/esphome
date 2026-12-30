from typing import Any

import esphome.codegen as cg
from esphome.components import audio, microphone, psram, speaker
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_NUM_CHANNELS,
    CONF_OUTPUT_SPEAKER,
    CONF_SAMPLE_RATE,
    CONF_TASK_STACK_IN_PSRAM,
    PLATFORM_ESP32,
)
from esphome.core.entity_helpers import inherit_property_from
from esphome.types import ConfigType

AUTO_LOAD = ["microphone"]
CODEOWNERS = ["@synesthesiam"]
loopback_ns = cg.esphome_ns.namespace("loopback")
LoopbackSpeaker = loopback_ns.class_("LoopbackSpeaker", cg.Component, speaker.Speaker)
LoopbackMicrophone = loopback_ns.class_("LoopbackMicrophone", microphone.Microphone)


def _set_limits(config: ConfigType) -> ConfigType:
    rate = config[CONF_SAMPLE_RATE]
    audio.set_stream_limits(min_sample_rate=rate, max_sample_rate=rate)(config)
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=1,
        max_channels=1,
        min_sample_rate=rate,
        max_sample_rate=rate,
    )(config[CONF_MICROPHONE])
    return config


CONFIG_SCHEMA = cv.All(
    audio.AUDIO_COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(LoopbackSpeaker),
            cv.Required(CONF_OUTPUT_SPEAKER): cv.use_id(speaker.Speaker),
            cv.Required(CONF_SAMPLE_RATE): cv.one_of(
                16000, 24000, 32000, 44100, 48000, int=True
            ),
            cv.Required(CONF_MICROPHONE): microphone.MICROPHONE_SCHEMA.extend(
                {
                    cv.Required(CONF_ID): cv.declare_id(LoopbackMicrophone),
                }
            ),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
    _set_limits,
)


def _fixed(value: Any) -> Any:
    # An output such as a passthrough resampler sets its width at runtime: nothing to check.
    return value if isinstance(value, int) else cv.UNDEFINED


def _validate_output(config: ConfigType) -> ConfigType:
    return audio.final_validate_audio_schema(
        "loopback",
        audio_device=CONF_OUTPUT_SPEAKER,
        bits_per_sample=_fixed(config.get(CONF_BITS_PER_SAMPLE)),
        channels=_fixed(config.get(CONF_NUM_CHANNELS)),
        sample_rate=config[CONF_SAMPLE_RATE],
    )(config)


FINAL_VALIDATE_SCHEMA = cv.All(
    inherit_property_from(CONF_BITS_PER_SAMPLE, CONF_OUTPUT_SPEAKER),
    inherit_property_from(CONF_NUM_CHANNELS, CONF_OUTPUT_SPEAKER),
    _validate_output,
)


async def to_code(config: ConfigType) -> None:
    mic_config = config[CONF_MICROPHONE]
    mic = cg.new_Pvariable(mic_config[CONF_ID], config[CONF_SAMPLE_RATE])
    await microphone.register_microphone(mic, mic_config)
    output = await cg.get_variable(config[CONF_OUTPUT_SPEAKER])
    var = cg.new_Pvariable(config[CONF_ID], output, mic, config[CONF_SAMPLE_RATE])
    await cg.register_component(var, config)
    await speaker.register_speaker(var, config)
    if config.get(CONF_TASK_STACK_IN_PSRAM):
        cg.add(var.set_task_stack_in_psram(True))
        psram.request_external_task_stack()
