"""One audio capture and feature extraction for the models on the same microphone."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_MICROPHONE
from esphome.core import ID
from esphome.types import ConfigType

from .. import esp32, microphone, ota, psram

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_audio_engine"
AUTO_LOAD = ["ring_buffer"]
DEPENDENCIES = ["microphone"]

CONF_ENGINE_ID = "engine_id"
CONF_FEATURES_STEP_SIZE = "features_step_size"
CONF_RING_BUFFER_DURATION = "ring_buffer_duration"
CONF_TASK_CORE = "task_core"
CONF_USE_LUT = "use_lut"

# Spectrogram features per slice, as in audio_consumer.h.
FEATURE_COUNT = 40
FEATURES_STEP_RANGE = cv.int_range(min=1, max=30)
# The capture buffer holds at least one feature window and at most a second of audio
DEFAULT_RING_BUFFER_DURATION = cv.TimePeriod(milliseconds=120)
RING_BUFFER_DURATION_SCHEMA = cv.time_period_range(
    cv.positive_time_period_milliseconds, min=DEFAULT_RING_BUFFER_DURATION, max="1s"
)

tflite_audio_engine_ns = cg.esphome_ns.namespace("tflite_audio_engine")
AudioConsumer = tflite_audio_engine_ns.class_("AudioConsumer")
AudioEngine = tflite_audio_engine_ns.class_("AudioEngine", cg.Component)


def validate_task_core(config: ConfigType, domain: str) -> ConfigType:
    """Reject task_core: 1 where the chip or the sdkconfig has no second core."""
    if config[CONF_TASK_CORE] != 1:
        return config
    esp32.only_on_variant(
        supported=[
            esp32.VARIANT_ESP32,
            esp32.VARIANT_ESP32S3,
            esp32.VARIANT_ESP32P4,
            esp32.VARIANT_ESP32H4,
            esp32.VARIANT_ESP32S31,
        ],
        msg_prefix=f"{domain} task_core: 1",
    )(config)
    if esp32.user_sdkconfig_bool("CONFIG_FREERTOS_UNICORE"):
        raise cv.Invalid("task_core: 1 requires FreeRTOS dual-core mode")
    return config


def init_models(engine: cg.MockObj, engine_id: ID, count: int) -> None:
    """Give the engine static storage for the models of its entries, whose number is known here."""
    storage = cg.static_storage(engine_id, AudioConsumer.operator("ptr"), count)
    cg.add(engine.set_model_storage(storage))


async def setup_engine(
    engine: cg.MockObj, config: ConfigType, stack_in_psram: bool
) -> None:
    """Configure an engine the caller declared. The caller sets the step size and adds the models."""
    if config[CONF_TASK_CORE] != -1:
        cg.add(engine.set_task_core(config[CONF_TASK_CORE]))
    if (duration := config.get(CONF_RING_BUFFER_DURATION)) is not None:
        cg.add(engine.set_ring_buffer_duration_ms(duration.total_milliseconds))
    if stack_in_psram:
        cg.add(engine.set_task_stack_in_psram(True))
        psram.request_external_task_stack()
    # Chosen at build time, so use_lut applies to every engine in the firmware: the table is compiled in
    # unless the caller sets use_lut: false.
    if config.get(CONF_USE_LUT, True):
        cg.add_define("USE_TFLITE_AUDIO_ENGINE_LUT")
    ota.request_ota_global_state_listener()
    esp32.add_idf_component(name="esphome/esp-micro-speech-features", ref="1.2.3")
    await cg.register_component(engine, {})
    mic_source = await microphone.microphone_source_to_code(config[CONF_MICROPHONE])
    cg.add(engine.set_microphone_source(mic_source))
