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
    CONF_PLATFORM,
    CONF_SAMPLE_RATE,
    CONF_TASK_STACK_IN_PSRAM,
    PLATFORM_ESP32,
)
from esphome.core.entity_helpers import inherit_property_from
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import register_merged

AUTO_LOAD = ["microphone"]
CODEOWNERS = ["@synesthesiam"]
loopback_ns = cg.esphome_ns.namespace("loopback")
LoopbackSpeaker = loopback_ns.class_("LoopbackSpeaker", cg.Component, speaker.Speaker)
LoopbackMicrophone = loopback_ns.class_("LoopbackMicrophone", microphone.Microphone)

CONF_MERGE_INTO = "merge_into"
RATES = [16000, 24000, 32000, 44100, 48000]
# Each merged loopback adds work to the microphone task of its target.
MAX_MERGED = 3


def _set_limits(config: ConfigType) -> ConfigType:
    rate = config[CONF_SAMPLE_RATE]
    audio.set_stream_limits(min_sample_rate=rate, max_sample_rate=rate)(config)
    if (mic := config.get(CONF_MICROPHONE)) is None:
        if CONF_TASK_STACK_IN_PSRAM in config:
            raise cv.Invalid(
                "A merged loopback has no task of its own; set task_stack_in_psram on the loopback it merges into",
                path=[CONF_TASK_STACK_IN_PSRAM],
            )
        return config
    mic_rate = mic.setdefault(CONF_SAMPLE_RATE, rate)
    if rate % mic_rate or mic_rate % 100:
        raise cv.Invalid(
            f"The microphone rate must divide the playback rate {rate} evenly and be a multiple of 100 Hz",
            path=[CONF_MICROPHONE, CONF_SAMPLE_RATE],
        )
    audio.set_stream_limits(
        min_bits_per_sample=16,
        max_bits_per_sample=16,
        min_channels=1,
        max_channels=1,
        min_sample_rate=mic_rate,
        max_sample_rate=mic_rate,
    )(mic)
    return config


CONFIG_SCHEMA = cv.All(
    audio.AUDIO_COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(LoopbackSpeaker),
            cv.Required(CONF_OUTPUT_SPEAKER): cv.use_id(speaker.Speaker),
            cv.Required(CONF_SAMPLE_RATE): cv.one_of(*RATES, int=True),
            cv.Exclusive(
                CONF_MICROPHONE, "reference"
            ): microphone.MICROPHONE_SCHEMA.extend(
                {
                    cv.Required(CONF_ID): cv.declare_id(LoopbackMicrophone),
                    # Any divisor of the playback rate with whole frames per 10 ms block, checked in _set_limits
                    cv.Optional(CONF_SAMPLE_RATE): cv.int_range(min=8000, max=48000),
                }
            ),
            # Adds this playback to the microphone of another loopback, for devices with several outputs
            cv.Exclusive(CONF_MERGE_INTO, "reference"): cv.use_id(LoopbackSpeaker),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
    cv.has_exactly_one_key(CONF_MICROPHONE, CONF_MERGE_INTO),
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


CONF_OUTPUT_SPEAKERS = "output_speakers"
# Speakers that pass the played frames of the speakers they wrap on to their own listeners
FORWARDING = {"resampler", "loopback", "router"}


def _played_outputs(output_id: Any) -> set[str]:
    """Return the speakers whose played frames reach a loopback that wraps this output."""
    found: set[str] = set()
    seen: set[str] = set()
    pending = [output_id]
    while pending:
        if (key := str(output_id := pending.pop())) in seen:
            continue
        seen.add(key)
        declaring = fv.get_declaring_config(output_id)
        if declaring.get(CONF_PLATFORM) not in FORWARDING:
            found.add(key)
        elif (inner := declaring.get(CONF_OUTPUT_SPEAKER)) is not None:
            pending.append(inner)
        else:
            pending.extend(declaring.get(CONF_OUTPUT_SPEAKERS, []))
    return found


def _validate_merge(config: ConfigType) -> ConfigType:
    if (target := config.get(CONF_MERGE_INTO)) is None:
        return config
    other = fv.get_declaring_config(target)
    if CONF_MICROPHONE not in other:
        raise cv.Invalid(
            "merge_into must name a loopback with a microphone", path=[CONF_MERGE_INTO]
        )
    merged = fv.platform_entries(
        domain="speaker", platform="loopback", match={CONF_MERGE_INTO: target}
    )
    if len(merged) > MAX_MERGED:
        raise cv.Invalid(
            f"At most {MAX_MERGED} loopback speakers can merge into the same microphone",
            path=[CONF_MERGE_INTO],
        )
    # Every frame an output reports as played advances the history of each loopback that wraps it, also through
    # resamplers, loopbacks and routers, so two loopbacks of one microphone cannot share an output.
    own = _played_outputs(config[CONF_OUTPUT_SPEAKER])
    if any(
        own & _played_outputs(entry[CONF_OUTPUT_SPEAKER])
        for entry in [other, *merged]
        if str(entry[CONF_ID]) != str(config[CONF_ID])
    ):
        raise cv.Invalid(
            "Loopback speakers merged into the same microphone need different output_speaker",
            path=[CONF_OUTPUT_SPEAKER],
        )
    if other[CONF_SAMPLE_RATE] != config[CONF_SAMPLE_RATE]:
        raise cv.Invalid(
            "A merged loopback needs the same sample_rate as the one it merges into",
            path=[CONF_SAMPLE_RATE],
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _validate_merge,
    inherit_property_from(CONF_BITS_PER_SAMPLE, CONF_OUTPUT_SPEAKER),
    inherit_property_from(CONF_NUM_CHANNELS, CONF_OUTPUT_SPEAKER),
    _validate_output,
)


async def to_code(config: ConfigType) -> None:
    output = await cg.get_variable(config[CONF_OUTPUT_SPEAKER])
    rate = config[CONF_SAMPLE_RATE]
    if (mic_config := config.get(CONF_MICROPHONE)) is not None:
        mic_rate = mic_config[CONF_SAMPLE_RATE]
        mic = cg.new_Pvariable(mic_config[CONF_ID], mic_rate)
        await microphone.register_microphone(mic, mic_config)
        var = cg.new_Pvariable(config[CONF_ID], output, mic, rate)
        if mic_rate != rate:
            cg.add(var.set_decimation(rate // mic_rate))
    else:
        target = await cg.get_variable(config[CONF_MERGE_INTO])
        var = cg.new_Pvariable(config[CONF_ID], output, cg.nullptr, rate)
        cg.add(register_merged(target, var))
    await cg.register_component(var, config)
    await speaker.register_speaker(var, config)
    if config.get(CONF_TASK_STACK_IN_PSRAM):
        cg.add(var.set_task_stack_in_psram(True))
        psram.request_external_task_stack()
