"""Wake word detection with a streaming model, on top of tflite_micro_runtime."""

import logging
from pathlib import Path

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32, microphone, ota, psram
from esphome.components.tflite_micro_runtime import (
    CONF_ON_RESULT,
    CONF_TENSOR_ARENA_SIZE,
    PER_MODEL_SCHEMA,
    TFLiteMicroHelper,
    declare_model,
    final_validate,
)
from esphome.components.tflite_micro_runtime.schema import TENSOR_ARENA_SIZE_SCHEMA
from esphome.components.tflite_model_io.model_reader import (
    read_model_io,
    read_model_operators,
)
from esphome.components.tflite_model_source import (
    resolve_model_manifest,
    resolve_model_source,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_CHANNELS,
    CONF_GAIN_FACTOR,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MODEL,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_VERSION,
)
from esphome.core import CORE
from esphome.helpers import fnv1a_32bit_hash
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_audio"

# The runtime is loaded for the model; only this component appears in the YAML.
AUTO_LOAD = ["ring_buffer", "tflite_micro_runtime"]
DEPENDENCIES = ["microphone"]
MULTI_CONF = True
# Other components load it for its engine, without an entry of their own.
MULTI_CONF_NO_DEFAULT = True

# Streaming state and resource tensors are not part of the model, so the
# generic estimator cannot size an audio arena.
AUDIO_DEFAULT_TENSOR_ARENA_SIZE = 100 * 1024
# Spectrogram features per slice, as in tflite_audio.h.
FEATURE_COUNT = 40
# The slices of one model input are counted in 8 bits.
MAX_SLICES = 255

CONF_ENGINE_ID = "engine_id"
CONF_FEATURES_STEP_SIZE = "features_step_size"
CONF_INFERENCE_INTERVAL = "inference_interval"
CONF_OUTPUT_INDEX = "output_index"
CONF_ON_DETECTION = "on_detection"
CONF_PREFER_INTERNAL_RAM = "prefer_internal_ram"
CONF_PROBABILITY_CUTOFF = "probability_cutoff"
CONF_RING_BUFFER_DURATION = "ring_buffer_duration"
CONF_SLIDING_WINDOW_SIZE = "sliding_window_size"
CONF_STOP_AFTER_DETECTION = "stop_after_detection"
CONF_TASK_CORE = "task_core"
CONF_WAKE_WORD = "wake_word"

# The capture buffer holds at least one feature window and at most a second of audio
DEFAULT_RING_BUFFER_DURATION = cv.TimePeriod(milliseconds=120)
RING_BUFFER_DURATION_SCHEMA = cv.time_period_range(
    cv.positive_time_period_milliseconds, min=DEFAULT_RING_BUFFER_DURATION, max="1s"
)

TUNING_DEFAULTS = {
    CONF_PROBABILITY_CUTOFF: 0.9,
    CONF_SLIDING_WINDOW_SIZE: 5,
    CONF_FEATURES_STEP_SIZE: 10,
}
V1_MANIFEST_VALUES = {CONF_FEATURES_STEP_SIZE: 20, CONF_TENSOR_ARENA_SIZE: 45672}

SLIDING_WINDOW_RANGE = cv.int_range(min=1, max=255)
FEATURES_STEP_RANGE = cv.int_range(min=1, max=30)
MANIFEST_KEYS = {
    "probability_cutoff": (CONF_PROBABILITY_CUTOFF, cv.float_range(min=0, max=1)),
    "sliding_window_size": (CONF_SLIDING_WINDOW_SIZE, SLIDING_WINDOW_RANGE),
    "sliding_window_average_size": (CONF_SLIDING_WINDOW_SIZE, SLIDING_WINDOW_RANGE),
    "feature_step_size": (CONF_FEATURES_STEP_SIZE, FEATURES_STEP_RANGE),
    "tensor_arena_size": (CONF_TENSOR_ARENA_SIZE, TENSOR_ARENA_SIZE_SCHEMA),
}
MANIFEST_MICRO_SCHEMA = cv.Schema(
    {cv.Optional(name): validator for name, (_, validator) in MANIFEST_KEYS.items()}
    | {
        cv.Optional("minimum_esphome_version"): cv.All(
            cv.version_number, cv.validate_esphome_version
        )
    },
    extra=cv.ALLOW_EXTRA,
)

tflite_audio_ns = cg.esphome_ns.namespace("tflite_audio")
# The component extends the helper, so the runtime finds the entry's model.
TFLiteAudio = tflite_audio_ns.class_("TFLiteAudio", TFLiteMicroHelper)
AudioEngine = tflite_audio_ns.class_("AudioEngine", cg.Component)


def manifest_values(manifest: dict) -> ConfigType:
    """The options a model manifest supplies; none for a manifest of another kind."""
    if "micro" not in manifest and manifest.get("type") != "micro":
        return {}
    try:
        with cv.prepend_path("micro"):
            micro = MANIFEST_MICRO_SCHEMA(manifest.get("micro"))
        values = dict(V1_MANIFEST_VALUES) if manifest.get(CONF_VERSION) == 1 else {}
        if CONF_WAKE_WORD in manifest:
            values[CONF_WAKE_WORD] = cv.string_strict(manifest[CONF_WAKE_WORD])
    except cv.Invalid as err:
        raise cv.Invalid(f"Invalid model manifest: {err}", path=[CONF_MODEL]) from err
    return values | {
        option: micro[name]
        for name, (option, _) in MANIFEST_KEYS.items()
        if name in micro
    }


def apply_manifest(config: ConfigType) -> ConfigType:
    """Fill in what the entry leaves out: from the manifest first, then the defaults."""
    manifest = resolve_model_manifest(config)
    values = {} if manifest is None else manifest_values(manifest)
    return TUNING_DEFAULTS | values | config


CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(TFLiteAudio),
            # Used by the first entry of each engine
            cv.GenerateID(CONF_ENGINE_ID): cv.declare_id(AudioEngine),
            cv.Optional(
                CONF_MICROPHONE, default={}
            ): microphone.microphone_source_schema(
                min_bits_per_sample=16,
                max_bits_per_sample=16,
                min_channels=1,
                max_channels=1,
            ),
            cv.Optional(CONF_WAKE_WORD): cv.string_strict,
            cv.Optional(CONF_PROBABILITY_CUTOFF): cv.percentage,
            cv.Optional(CONF_SLIDING_WINDOW_SIZE): SLIDING_WINDOW_RANGE,
            cv.Optional(CONF_FEATURES_STEP_SIZE): FEATURES_STEP_RANGE,
            cv.Optional(CONF_STOP_AFTER_DETECTION, default=True): cv.boolean,
            # The class to detect, for a model with several output classes
            cv.Optional(CONF_OUTPUT_INDEX, default=0): cv.int_range(min=0, max=255),
            # Feature slices between two inferences of a model without internal state
            cv.Optional(CONF_INFERENCE_INTERVAL): cv.int_range(min=1, max=255),
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            # The task of the engine this entry joins; entries that differ get an engine each
            cv.Optional(CONF_TASK_CORE, default=-1): cv.int_range(min=-1, max=1),
            cv.Optional(CONF_RING_BUFFER_DURATION): RING_BUFFER_DURATION_SCHEMA,
            # Place the tensor arena in internal RAM when it fits; the model data stays in flash
            cv.Optional(CONF_PREFER_INTERNAL_RAM, default=False): cv.boolean,
            cv.Optional(CONF_ON_DETECTION): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_RESULT): cv.invalid(
                f"tflite_audio reports detections through {CONF_ON_DETECTION}"
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    apply_manifest,
)


def validate_model_io(
    model_path: Path, output_index: int = 0, inference_interval: int | None = None
) -> None:
    """Reject a model the detector cannot fill or read."""
    try:
        model_io = read_model_io(model_path)
        # A streaming model keeps its history in variables, which this operator creates.
        stateful = "VAR_HANDLE" in read_model_operators(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    if stateful and inference_interval is not None:
        raise cv.Invalid(
            f"Model '{name}' is a streaming model, which keeps its own history; "
            f"{CONF_INFERENCE_INTERVAL} would feed it slices it has already seen. "
            f"Remove {CONF_INFERENCE_INTERVAL}"
        )
    if len(model_io.inputs) != 1 or len(model_io.outputs) != 1:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.inputs)} inputs and "
            f"{len(model_io.outputs)} outputs; a wake word model has one of each"
        )
    spec = model_io.inputs[0]
    shape = list(spec.shape)
    if (
        spec.type != "int8"
        or len(shape) != 3
        or shape[0] != 1
        or not 1 <= shape[1] <= MAX_SLICES
        or shape[2] != FEATURE_COUNT
    ):
        raise cv.Invalid(
            f"Model '{name}' declares the input {spec.type} {shape}; a wake word "
            f"model needs int8 [1, 1-{MAX_SLICES} slices, {FEATURE_COUNT}]"
        )
    # Valid, but probably not what was meant: the model never sees overlapping windows.
    if not stateful and inference_interval is None and shape[1] > 1:
        _LOGGER.warning(
            "Model '%s' keeps no history of its own and takes %d slices at once; "
            "without %s it only sees separate blocks of them",
            name,
            shape[1],
            CONF_INFERENCE_INTERVAL,
        )
    output = model_io.outputs[0]
    out_shape = list(output.shape)
    if (
        output.type not in ("uint8", "int8")
        or len(out_shape) != 2
        or out_shape[0] != 1
        or out_shape[1] <= output_index
    ):
        raise cv.Invalid(
            f"Model '{name}' declares the output {output.type} {out_shape}; a wake "
            f"word model needs uint8 or int8 [1, N] with a class {output_index}"
        )


def validate_task_core(config: ConfigType, domain: str = DOMAIN) -> ConfigType:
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


def _validate_model(config: ConfigType) -> ConfigType:
    final_validate(config)
    model_path, _ = resolve_model_source(config)
    validate_model_io(
        model_path, config[CONF_OUTPUT_INDEX], config.get(CONF_INFERENCE_INTERVAL)
    )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(
                CONF_MICROPHONE
            ): microphone.final_validate_microphone_source_schema(
                "tflite_audio", sample_rate=16000
            ),
        },
        extra=cv.ALLOW_EXTRA,
    ),
    validate_task_core,
    _validate_model,
)


def engine_key(config: ConfigType) -> tuple:
    """What two models must have in common to share the capture and the features."""
    source = config[CONF_MICROPHONE]
    return (
        str(source[CONF_MICROPHONE]),
        source[CONF_BITS_PER_SAMPLE],
        tuple(source[CONF_CHANNELS]),
        source[CONF_GAIN_FACTOR],
        config[CONF_FEATURES_STEP_SIZE],
        config[CONF_TASK_CORE],
        config.get(
            CONF_RING_BUFFER_DURATION, DEFAULT_RING_BUFFER_DURATION
        ).total_milliseconds,
    )


async def _engine_for(config: ConfigType) -> cg.MockObj:
    """The engine of this entry, created by the first entry that needs it."""
    engines = CORE.data.setdefault(DOMAIN, {})
    key = engine_key(config)
    if (engine := engines.get(key)) is not None:
        return engine
    # Stored and sized before the first await, so no other entry can slip in between.
    engine = engines[key] = cg.new_Pvariable(config[CONF_ENGINE_ID])
    entries = [e for e in CORE.config[DOMAIN] if engine_key(e) == key]
    cg.add(engine.init_models(len(entries)))
    cg.add(engine.set_features_step_size(config[CONF_FEATURES_STEP_SIZE]))
    if config[CONF_TASK_CORE] != -1:
        cg.add(engine.set_task_core(config[CONF_TASK_CORE]))
    if (duration := config.get(CONF_RING_BUFFER_DURATION)) is not None:
        cg.add(engine.set_ring_buffer_duration_ms(duration.total_milliseconds))
    if any(e.get(CONF_TASK_STACK_IN_PSRAM) for e in entries):
        cg.add(engine.set_task_stack_in_psram(True))
        psram.request_external_task_stack()
    ota.request_ota_state_listeners()
    await cg.register_component(engine, {})
    mic_source = await microphone.microphone_source_to_code(config[CONF_MICROPHONE])
    cg.add(engine.set_microphone_source(mic_source))
    return engine


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then add it to its engine."""
    # Set before declare_model() runs the generic estimator, which rejects the
    # resource tensors a streaming model contains.
    if CONF_TENSOR_ARENA_SIZE not in config:
        config[CONF_TENSOR_ARENA_SIZE] = AUDIO_DEFAULT_TENSOR_ARENA_SIZE
    var, _ = await declare_model(config)
    # The inference task loads the model, with resource variables of its own.
    cg.add(var.set_defer_load(True))

    engine = await _engine_for(config)
    cg.add(var.set_engine(engine))
    cg.add(engine.add_model(var))
    cg.add(var.set_wake_word(config.get(CONF_WAKE_WORD, str(config[CONF_ID]))))
    # The detector compares quantized probabilities, 0-255.
    cg.add(var.set_probability_cutoff(int(config[CONF_PROBABILITY_CUTOFF] * 255)))
    cg.add(var.set_sliding_window_size(config[CONF_SLIDING_WINDOW_SIZE]))
    cg.add(var.set_stop_after_detection(config[CONF_STOP_AFTER_DETECTION]))
    if config[CONF_OUTPUT_INDEX]:
        cg.add(var.set_output_index(config[CONF_OUTPUT_INDEX]))
    if (interval := config.get(CONF_INFERENCE_INTERVAL)) is not None:
        cg.add(var.set_inference_interval(interval))
    if config[CONF_PREFER_INTERNAL_RAM]:
        cg.add(var.set_arena_prefer_internal(True))
    cg.add(var.set_preference_key(fnv1a_32bit_hash(f"{DOMAIN} {config[CONF_ID]}")))
    esp32.add_idf_component(name="esphome/esp-micro-speech-features", ref="1.2.3")

    if on_detected := config.get(CONF_ON_DETECTION):
        await automation.build_automation(
            var.get_wake_word_detected_trigger(),
            [(cg.StringRef, "wake_word")],
            on_detected,
        )


TFLITE_AUDIO_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(TFLiteAudio)}
)

for _action in ("start", "stop", "enable", "disable"):
    automation.register_apply_action(
        f"tflite_audio.{_action}",
        TFLITE_AUDIO_ACTION_SCHEMA,
        automation.ApplyCall(f"{_action}()"),
    )
for _condition in ("is_running", "is_enabled"):
    automation.register_apply_condition(
        f"tflite_audio.{_condition}", TFLITE_AUDIO_ACTION_SCHEMA, f"{_condition}()"
    )
