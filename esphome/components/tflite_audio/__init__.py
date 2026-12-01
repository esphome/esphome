"""Wake word detection with a streaming model, on top of tflite_micro_runtime.

Each entry is one model. The models of one microphone share an engine, which captures
the audio and turns it into spectrogram features once. The runtime and its
sub-components load and run the models. A JSON manifest that names the model also
supplies the tuning values the entry does not set.
"""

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
from esphome.components.tflite_model_io.model_reader import read_model_io
from esphome.components.tflite_model_source import (
    resolve_model_manifest,
    resolve_model_source,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BITS_PER_SAMPLE,
    CONF_CHANNELS,
    CONF_FRAMEWORK,
    CONF_GAIN_FACTOR,
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MODEL,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_VERSION,
    PLATFORM_ESP32,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.helpers import fnv1a_32bit_hash
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_audio"

# The runtime is loaded for the model; only this component appears in the YAML.
AUTO_LOAD = ["ring_buffer", "tflite_micro_runtime"]
DEPENDENCIES = ["microphone"]
MULTI_CONF = True

# Streaming state and resource tensors are not part of the model, so the
# generic estimator cannot size an audio arena.
AUDIO_DEFAULT_TENSOR_ARENA_SIZE = 100 * 1024
# Spectrogram features per slice, as in tflite_audio.h.
FEATURE_COUNT = 40

CONF_ENGINE_ID = "engine_id"
CONF_FEATURES_STEP_SIZE = "features_step_size"
CONF_ON_DETECTION = "on_detection"
CONF_PROBABILITY_CUTOFF = "probability_cutoff"
CONF_RING_BUFFER_DURATION = "ring_buffer_duration"
CONF_SLIDING_WINDOW_SIZE = "sliding_window_size"
CONF_STOP_AFTER_DETECTION = "stop_after_detection"
CONF_TASK_CORE = "task_core"
CONF_WAKE_WORD = "wake_word"

# Used when neither the entry nor a manifest sets them.
TUNING_DEFAULTS = {
    CONF_PROBABILITY_CUTOFF: 0.9,
    CONF_SLIDING_WINDOW_SIZE: 5,
    CONF_FEATURES_STEP_SIZE: 10,
}
# What the models of a version 1 manifest need; that format does not name them.
V1_MANIFEST_VALUES = {CONF_FEATURES_STEP_SIZE: 20, CONF_TENSOR_ARENA_SIZE: 45672}

PROBABILITY_CUTOFF_RANGE = cv.float_range(min=0, max=1)
SLIDING_WINDOW_RANGE = cv.int_range(min=1, max=255)
FEATURES_STEP_RANGE = cv.int_range(min=1, max=30)

# The "micro" section of a manifest, in the format micro_wake_word reads.
MANIFEST_MICRO_SCHEMA = cv.Schema(
    {
        cv.Optional("probability_cutoff"): PROBABILITY_CUTOFF_RANGE,
        cv.Optional("sliding_window_size"): SLIDING_WINDOW_RANGE,
        # The name in version 1
        cv.Optional("sliding_window_average_size"): SLIDING_WINDOW_RANGE,
        cv.Optional("feature_step_size"): FEATURES_STEP_RANGE,
        cv.Optional("tensor_arena_size"): cv.int_range(min=1),
        cv.Optional("minimum_esphome_version"): cv.All(
            cv.version_number, cv.validate_esphome_version
        ),
    },
    extra=cv.ALLOW_EXTRA,
)
# From the name in the manifest to the option it supplies
MANIFEST_KEYS = {
    "probability_cutoff": CONF_PROBABILITY_CUTOFF,
    "sliding_window_size": CONF_SLIDING_WINDOW_SIZE,
    "sliding_window_average_size": CONF_SLIDING_WINDOW_SIZE,
    "feature_step_size": CONF_FEATURES_STEP_SIZE,
    "tensor_arena_size": CONF_TENSOR_ARENA_SIZE,
}

tflite_audio_ns = cg.esphome_ns.namespace("tflite_audio")
# The component extends the helper, so the runtime finds the entry's model.
TFLiteAudio = tflite_audio_ns.class_("TFLiteAudio", TFLiteMicroHelper)
AudioEngine = tflite_audio_ns.class_("AudioEngine", cg.Component)


def manifest_values(manifest: dict) -> ConfigType:
    """The options a model manifest supplies; none for a manifest of another kind."""
    if "micro" not in manifest:
        return {}
    try:
        micro = MANIFEST_MICRO_SCHEMA(manifest["micro"])
        values = dict(V1_MANIFEST_VALUES) if manifest.get(CONF_VERSION) == 1 else {}
        if CONF_WAKE_WORD in manifest:
            values[CONF_WAKE_WORD] = cv.string_strict(manifest[CONF_WAKE_WORD])
    except cv.Invalid as err:
        raise cv.Invalid(f"Invalid model manifest: {err}", path=[CONF_MODEL]) from err
    values.update(
        {option: micro[key] for key, option in MANIFEST_KEYS.items() if key in micro}
    )
    return values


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
            # No schema defaults: apply_manifest fills these in.
            cv.Optional(CONF_PROBABILITY_CUTOFF): cv.percentage,
            cv.Optional(CONF_SLIDING_WINDOW_SIZE): SLIDING_WINDOW_RANGE,
            cv.Optional(CONF_FEATURES_STEP_SIZE): FEATURES_STEP_RANGE,
            cv.Optional(CONF_STOP_AFTER_DETECTION, default=True): cv.boolean,
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            # -1 leaves the choice to the scheduler
            cv.Optional(CONF_TASK_CORE): cv.int_range(min=-1, max=1),
            cv.Optional(CONF_RING_BUFFER_DURATION): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=120), max=cv.TimePeriod(seconds=1)
                ),
            ),
            cv.Optional(CONF_ON_DETECTION): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_RESULT): cv.invalid(
                f"tflite_audio reports detections through {CONF_ON_DETECTION}"
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    apply_manifest,
)


def validate_model_io(model_path: Path) -> None:
    """Reject a model the streaming detector cannot fill or read."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    if len(model_io.inputs) != 1 or len(model_io.outputs) != 1:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.inputs)} inputs and "
            f"{len(model_io.outputs)} outputs; a streaming wake word model has one of each"
        )
    spec = model_io.inputs[0]
    shape = list(spec.shape)
    if (
        spec.type != "int8"
        or len(shape) != 3
        or shape[0] != 1
        or shape[1] < 1
        or shape[2] != FEATURE_COUNT
    ):
        raise cv.Invalid(
            f"Model '{name}' declares the input {spec.type} {shape}; a streaming wake "
            f"word model needs int8 [1, slices, {FEATURE_COUNT}]"
        )
    output = model_io.outputs[0]
    if output.type != "uint8" or list(output.shape) != [1, 1]:
        raise cv.Invalid(
            f"Model '{name}' declares the output {output.type} {list(output.shape)}; a "
            f"streaming wake word model needs uint8 [1, 1]"
        )


def _validate_model(config: ConfigType) -> ConfigType:
    final_validate(config)
    model_path, _ = resolve_model_source(config)
    validate_model_io(model_path)
    return config


def _validate_task_core(config: ConfigType) -> None:
    if config.get(CONF_TASK_CORE) != 1:
        return
    esp32.only_on_variant(
        supported=[
            esp32.VARIANT_ESP32,
            esp32.VARIANT_ESP32S3,
            esp32.VARIANT_ESP32P4,
            esp32.VARIANT_ESP32H4,
            esp32.VARIANT_ESP32S31,
        ],
        msg_prefix="tflite_audio task_core: 1",
    )(config)
    sdkconfig = fv.full_config.get()[PLATFORM_ESP32][CONF_FRAMEWORK][
        esp32.CONF_SDKCONFIG_OPTIONS
    ]
    if sdkconfig.get("CONFIG_FREERTOS_UNICORE") == "y":
        raise cv.Invalid("task_core: 1 requires FreeRTOS dual-core mode")


def check_engine_options(entries: list[ConfigType]) -> None:
    """Reject two settings for the one task and buffer that entries share."""
    for option in (CONF_TASK_CORE, CONF_RING_BUFFER_DURATION):
        values = [e[option] for e in entries if option in e]
        if any(value != values[0] for value in values):
            raise cv.Invalid(
                f"Entries that share an engine (same microphone settings and "
                f"{CONF_FEATURES_STEP_SIZE}) have different values for {option}",
                path=[option],
            )


def _validate_engine_options(config: ConfigType) -> None:
    _validate_task_core(config)
    key = engine_key(config)
    check_engine_options(
        [e for e in fv.full_config.get()[DOMAIN] if engine_key(e) == key]
    )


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
    _validate_model,
    _validate_engine_options,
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
    if any(e.get(CONF_TASK_STACK_IN_PSRAM) for e in entries):
        cg.add(engine.set_task_stack_in_psram(True))
        psram.request_external_task_stack()
    # Equal wherever they are set; check_engine_options() saw to that.
    shared = {key: value for entry in entries for key, value in entry.items()}
    if (core := shared.get(CONF_TASK_CORE)) is not None:
        cg.add(engine.set_task_core(core))
    if (duration := shared.get(CONF_RING_BUFFER_DURATION)) is not None:
        cg.add(engine.set_ring_buffer_duration(duration.total_milliseconds))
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
    # Where the enable state is saved
    cg.add(var.set_preference_key(fnv1a_32bit_hash(f"{DOMAIN} {config[CONF_ID]}")))
    esp32.add_idf_component(name="esphome/esp-micro-speech-features", ref="1.2.3")

    if on_detected := config.get(CONF_ON_DETECTION):
        await automation.build_automation(
            var.get_wake_word_detected_trigger(),
            [(cg.std_string, "wake_word")],
            on_detected,
        )


TFLITE_AUDIO_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(TFLiteAudio)}
)

automation.register_apply_action(
    "tflite_audio.start",
    TFLITE_AUDIO_ACTION_SCHEMA,
    automation.ApplyCall("start()"),
)
automation.register_apply_action(
    "tflite_audio.stop",
    TFLITE_AUDIO_ACTION_SCHEMA,
    automation.ApplyCall("stop()"),
)
automation.register_apply_condition(
    "tflite_audio.is_running", TFLITE_AUDIO_ACTION_SCHEMA, "is_running()"
)
automation.register_apply_action(
    "tflite_audio.enable",
    TFLITE_AUDIO_ACTION_SCHEMA,
    automation.ApplyCall("enable()"),
)
automation.register_apply_action(
    "tflite_audio.disable",
    TFLITE_AUDIO_ACTION_SCHEMA,
    automation.ApplyCall("disable()"),
)
automation.register_apply_condition(
    "tflite_audio.is_enabled", TFLITE_AUDIO_ACTION_SCHEMA, "is_enabled()"
)
