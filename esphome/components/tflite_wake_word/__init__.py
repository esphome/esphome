"""Wake word detection on tflite_audio, with micro_wake_word's YAML and manifests.

The schema, manifests, voice activity model and actions are those of ESPHome's micro_wake_word, with the
multi-class and non-streaming models of esphome/esphome#23387. Each model is a tflite_audio detector on the
shared tflite_micro_runtime, and one tflite_audio engine captures the audio and computes their features.
"""

import hashlib
import json
import logging
from pathlib import Path
import re
from urllib.parse import urljoin

from esphome import automation, external_files, git
from esphome.bundle import add_bundle_file
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEBUG,
    CONF_FILE,
    CONF_ID,
    CONF_INTERNAL,
    CONF_MICROPHONE,
    CONF_MODEL,
    CONF_PASSWORD,
    CONF_PATH,
    CONF_RAW_DATA_ID,
    CONF_REF,
    CONF_REFRESH,
    CONF_TASK_STACK_IN_PSRAM,
    CONF_TYPE,
    CONF_URL,
    CONF_USERNAME,
    TYPE_GIT,
    TYPE_LOCAL,
)
from esphome.core import CORE
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

from .. import microphone, psram
from ..const import CONF_ON_WAKE_WORD_DETECTED
from ..http_request import validate_url
from ..tflite_audio import (
    CONF_INFERENCE_INTERVAL,
    CONF_OUTPUT_INDEX,
    CONF_PREFER_INTERNAL_RAM,
    CONF_PROBABILITY_CUTOFF,
    CONF_SLIDING_WINDOW_SIZE,
    CONF_STOP_AFTER_DETECTION,
    SLIDING_WINDOW_RANGE,
    TFLiteAudio,
    validate_model_io,
)
from ..tflite_audio_engine import (
    CONF_ENGINE_ID,
    CONF_RING_BUFFER_DURATION,
    CONF_TASK_CORE,
    FEATURES_STEP_RANGE,
    RING_BUFFER_DURATION_SCHEMA,
    AudioEngine,
    init_models,
    setup_engine,
    validate_task_core,
)
from ..tflite_micro_runtime import (
    CONF_TENSOR_ARENA_SIZE,
    declare_model,
    final_validate as runtime_final_validate,
)
from ..tflite_micro_runtime.schema import CONF_COMPRESSED, TENSOR_ARENA_SIZE_SCHEMA

_LOGGER = logging.getLogger(__name__)

AUTO_LOAD = ["ring_buffer", "tflite_audio", "tflite_micro_runtime"]
CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["microphone"]

DOMAIN = "tflite_wake_word"

CONF_DETECTOR_ID = "detector_id"
CONF_FEATURE_STEP_SIZE = "feature_step_size"
CONF_MODELS = "models"
CONF_SLIDING_WINDOW_AVERAGE_SIZE = "sliding_window_average_size"
CONF_VAD = "vad"

TYPE_HTTP = "http"

tflite_wake_word_ns = cg.esphome_ns.namespace("tflite_wake_word")

TFLiteWakeWord = tflite_wake_word_ns.class_("TFLiteWakeWord", cg.Component)


WakeWordModel = tflite_wake_word_ns.class_("WakeWordModel")


def _validate_json_filename(value):
    value = cv.string(value)
    if not value.endswith(".json"):
        raise cv.Invalid("Manifest filename must end with .json")
    return value


def _process_git_source(config):
    repo_dir, _ = git.clone_or_update(
        url=config[CONF_URL],
        ref=config.get(CONF_REF),
        refresh=config[CONF_REFRESH],
        domain=DOMAIN,
        username=config.get(CONF_USERNAME),
        password=config.get(CONF_PASSWORD),
    )

    if not (repo_dir / config[CONF_FILE]).exists():
        raise cv.Invalid("File does not exist in repository")

    return config


CV_GIT_SCHEMA = cv.GIT_SCHEMA
if isinstance(CV_GIT_SCHEMA, dict):
    CV_GIT_SCHEMA = cv.Schema(CV_GIT_SCHEMA)

GIT_SCHEMA = cv.All(
    CV_GIT_SCHEMA.extend(
        {
            cv.Required(CONF_FILE): _validate_json_filename,
            cv.Optional(CONF_REFRESH, default="1d"): cv.All(
                cv.string, cv.source_refresh
            ),
        }
    ),
    _process_git_source,
)


KEY_AUTHOR = "author"
KEY_MICRO = "micro"
KEY_MINIMUM_ESPHOME_VERSION = "minimum_esphome_version"
KEY_TRAINED_LANGUAGES = "trained_languages"
KEY_VERSION = "version"
KEY_WAKE_WORD = "wake_word"
KEY_WEBSITE = "website"

MANIFEST_SCHEMA_V1 = cv.Schema(
    {
        cv.Required(CONF_TYPE): "micro",
        cv.Required(KEY_WAKE_WORD): cv.string,
        cv.Required(KEY_AUTHOR): cv.string,
        cv.Required(KEY_WEBSITE): cv.url,
        cv.Required(KEY_VERSION): cv.All(cv.int_, 1),
        cv.Required(CONF_MODEL): cv.string,
        cv.Required(KEY_MICRO): cv.Schema(
            {
                cv.Required(CONF_PROBABILITY_CUTOFF): cv.percentage,
                cv.Required(CONF_SLIDING_WINDOW_AVERAGE_SIZE): SLIDING_WINDOW_RANGE,
                cv.Optional(KEY_MINIMUM_ESPHOME_VERSION): cv.All(
                    cv.version_number, cv.validate_esphome_version
                ),
            }
        ),
    }
)

MANIFEST_SCHEMA_V2 = cv.Schema(
    {
        cv.Required(CONF_TYPE): "micro",
        cv.Required(CONF_MODEL): cv.string,
        cv.Required(KEY_AUTHOR): cv.string,
        cv.Required(KEY_VERSION): cv.All(cv.int_, 2),
        cv.Required(KEY_WAKE_WORD): cv.string,
        cv.Required(KEY_TRAINED_LANGUAGES): cv.ensure_list(cv.string),
        cv.Optional(KEY_WEBSITE): cv.url,
        cv.Required(KEY_MICRO): cv.Schema(
            {
                cv.Required(CONF_FEATURE_STEP_SIZE): FEATURES_STEP_RANGE,
                cv.Required(CONF_TENSOR_ARENA_SIZE): TENSOR_ARENA_SIZE_SCHEMA,
                cv.Required(CONF_PROBABILITY_CUTOFF): cv.percentage,
                cv.Required(CONF_SLIDING_WINDOW_SIZE): SLIDING_WINDOW_RANGE,
                cv.Required(KEY_MINIMUM_ESPHOME_VERSION): cv.All(
                    cv.version_number, cv.validate_esphome_version
                ),
            }
        ),
    }
)


def _compute_local_file_path(config: dict) -> Path:
    return external_files.compute_local_file_path(DOMAIN, config[CONF_URL])


def _convert_manifest_v1_to_v2(v1_manifest):
    v2_manifest = v1_manifest.copy()

    v2_manifest[KEY_VERSION] = 2
    v2_manifest[KEY_MICRO][CONF_SLIDING_WINDOW_SIZE] = v1_manifest[KEY_MICRO][
        CONF_SLIDING_WINDOW_AVERAGE_SIZE
    ]
    del v2_manifest[KEY_MICRO][CONF_SLIDING_WINDOW_AVERAGE_SIZE]

    # Original Inception-based V1 manifest models require a minimum of 45672 bytes
    v2_manifest[KEY_MICRO][CONF_TENSOR_ARENA_SIZE] = 45672
    # Original Inception-based V1 manifest models use a 20 ms feature step size
    v2_manifest[KEY_MICRO][CONF_FEATURE_STEP_SIZE] = 20
    # Original Inception-based V1 manifest models were trained only on TTS English samples
    v2_manifest[KEY_TRAINED_LANGUAGES] = ["en"]

    return v2_manifest


def _validate_manifest_version(manifest_data):
    if manifest_version := manifest_data.get(KEY_VERSION):
        if manifest_version == 1:
            try:
                return MANIFEST_SCHEMA_V1(manifest_data)
            except cv.Invalid as e:
                raise cv.Invalid(f"Invalid manifest file: {e}") from e
        elif manifest_version == 2:
            try:
                return MANIFEST_SCHEMA_V2(manifest_data)
            except cv.Invalid as e:
                raise cv.Invalid(f"Invalid manifest file: {e}") from e
        else:
            raise cv.Invalid("Invalid manifest version")
    else:
        raise cv.Invalid("Invalid manifest file, missing 'version' key")


HTTP_SCHEMA = cv.Schema(
    {
        # validate_url only accepts http(s), so git shorthands ("github://...") are
        # rejected here and fall through to the git branch.
        cv.Required(CONF_URL): validate_url,
    }
)


def _register_local_model_file(config: ConfigType) -> ConfigType:
    """Register the model file that the manifest points to, so bundles include it.

    The manifest names its model file relative to itself, so that path never appears
    in the YAML and bundle discovery cannot find it on its own.

    Problems with the manifest are logged and ignored here rather than raised. Loading
    the manifest later reports them with better messages, and raising would be
    swallowed by the shorthand validator, which then reports a confusing error about a
    missing file in a git repository. Logging keeps the skipped registration
    diagnosable if the manifest is only briefly unreadable, since the bundle would
    then be built without the model file.
    """
    manifest_path: Path = config[CONF_PATH]
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        model = manifest[CONF_MODEL]
    except (OSError, ValueError, KeyError, TypeError) as err:
        _LOGGER.debug("Not registering a model file from %s: %s", manifest_path, err)
        return config
    if not isinstance(model, str):
        _LOGGER.debug(
            "Not registering a model file from %s: 'model' is %s, expected a string",
            manifest_path,
            type(model).__name__,
        )
        return config
    add_bundle_file(manifest_path.parent / model)
    return config


LOCAL_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_PATH): cv.All(_validate_json_filename, cv.file_),
        }
    ),
    _register_local_model_file,
)


# Bare model names in the official repository ("okay_nabu"); a "/", ":" or "@" marks a path, url or git shorthand
_MODEL_NAME_RE = re.compile(r"[A-Za-z0-9_.-]+")


def _validate_source_model_name(value):
    if not isinstance(value, str):
        raise cv.Invalid("Model name must be a string")

    if value.endswith(".json"):
        raise cv.Invalid("Model name must not end with .json")

    if not _MODEL_NAME_RE.fullmatch(value):
        raise cv.Invalid("Model name may only contain letters, numbers, . _ -")

    return MODEL_SOURCE_SCHEMA(
        {
            CONF_TYPE: TYPE_HTTP,
            CONF_URL: f"https://github.com/esphome/micro-wake-word-models/raw/main/models/v2/{value}.json",
        }
    )


def _validate_source_shorthand(value):
    if not isinstance(value, str):
        raise cv.Invalid("Shorthand only for strings")

    # The shape of the value picks one source, so that the reason it is rejected is reported.
    if value.startswith(("http://", "https://")):
        return MODEL_SOURCE_SCHEMA({CONF_TYPE: TYPE_HTTP, CONF_URL: value})
    if "://" not in value:
        if _MODEL_NAME_RE.fullmatch(value) and not value.endswith(".json"):
            return _validate_source_model_name(value)
        return MODEL_SOURCE_SCHEMA({CONF_TYPE: TYPE_LOCAL, CONF_PATH: value})

    try:
        git_file = git.GitFile.from_shorthand(value)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err

    conf = {
        CONF_TYPE: TYPE_GIT,
        CONF_URL: git_file.git_url,
        CONF_FILE: git_file.filename,
    }
    if git_file.ref:
        conf[CONF_REF] = git_file.ref
    return MODEL_SOURCE_SCHEMA(conf)


_TYPED_SOURCE_SCHEMA = cv.typed_schema(
    {
        TYPE_GIT: GIT_SCHEMA,
        TYPE_LOCAL: LOCAL_SCHEMA,
        TYPE_HTTP: HTTP_SCHEMA,
    }
)


@schema_extractor("schema")
def MODEL_SOURCE_SCHEMA(value):
    """A shorthand string or a mapping with a type. Not cv.Any, which would hide why it is rejected."""
    if value is SCHEMA_EXTRACT:
        return _TYPED_SOURCE_SCHEMA
    if isinstance(value, str):
        return _validate_source_shorthand(value)
    return _TYPED_SOURCE_SCHEMA(value)


# Without the model key: each schema below declares its own, so the language schema keeps the source type
_BASE_MODEL_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_PROBABILITY_CUTOFF): cv.percentage,
        cv.Optional(CONF_SLIDING_WINDOW_SIZE): SLIDING_WINDOW_RANGE,
        cv.Optional(CONF_INTERNAL, default=False): cv.boolean,
        cv.GenerateID(CONF_RAW_DATA_ID): cv.declare_id(cg.uint8),
        # The tflite_audio detector that runs the model
        cv.GenerateID(CONF_DETECTOR_ID): cv.declare_id(TFLiteAudio),
    }
)

MODEL_SCHEMA = _BASE_MODEL_SCHEMA.extend(
    {
        # The voice activity model has no id, so no action can name it
        cv.GenerateID(CONF_ID): cv.declare_id(WakeWordModel),
        # The VAD model has a default; a wake word does not
        cv.Required(CONF_MODEL): MODEL_SOURCE_SCHEMA,
        # The class to detect, for a model with several output classes
        cv.Optional(CONF_OUTPUT_INDEX, default=0): cv.int_range(min=0, max=255),
        # Feature slices between two inferences of a model without internal state
        cv.Optional(CONF_INFERENCE_INTERVAL): cv.int_range(min=1, max=255),
    }
)

# Provides a default VAD model that could be overridden
VAD_MODEL_SCHEMA = _BASE_MODEL_SCHEMA.extend(
    cv.Schema(
        {
            cv.Optional(
                CONF_MODEL,
                default="vad",
            ): MODEL_SOURCE_SCHEMA,
        }
    )
)


@schema_extractor("schema")
def _maybe_empty_vad_schema(value):
    if value is SCHEMA_EXTRACT:
        return VAD_MODEL_SCHEMA
    # A default VAD model, with nothing overridden
    if value is None:
        value = {}
    return VAD_MODEL_SCHEMA(value)


def _download_http_models(config: ConfigType) -> ConfigType:
    """Download every http-sourced manifest and model file in two concurrent
    batches (all manifests, then all model files).

    The model file's URL only becomes known once its manifest has been
    fetched and parsed, so the two stages cannot be merged into one batch.
    """
    model_parameters = [*config[CONF_MODELS]]
    if vad := config.get(CONF_VAD):
        model_parameters.append(vad)
    # Keyed by cache path so a URL referenced twice is fetched and parsed once
    http_models: dict[Path, str] = {
        _compute_local_file_path(model_config): model_config[CONF_URL]
        for parameters in model_parameters
        if (model_config := parameters.get(CONF_MODEL)) is not None
        and model_config.get(CONF_TYPE) == TYPE_HTTP
    }
    if not http_models:
        return config

    external_files.download_content_many(
        (
            external_files.RemoteFile(url, path / "manifest.json")
            for path, url in http_models.items()
        ),
        description="wake word manifest(s)",
    )

    model_files: list[external_files.RemoteFile] = []
    errors: list[cv.Invalid] = []
    for path, url in http_models.items():
        try:
            manifest_data = json.loads((path / "manifest.json").read_bytes())
        except (OSError, ValueError) as e:
            errors.append(cv.Invalid(f"Invalid manifest file at {url}: {e}"))
            continue
        if not isinstance(manifest_data, dict):
            errors.append(
                cv.Invalid(f"Manifest file at {url} must contain a JSON object")
            )
            continue
        model = manifest_data.get(CONF_MODEL)
        if not isinstance(model, str):
            errors.append(
                cv.Invalid(f"Manifest file at {url} is missing the 'model' key")
            )
            continue
        destination = (path / model).resolve()
        if not destination.is_relative_to(path.resolve()):
            errors.append(
                cv.Invalid(f"Manifest file at {url} names a model outside its folder")
            )
            continue
        model_files.append(external_files.RemoteFile(urljoin(url, model), destination))
    if errors:
        raise cv.MultipleInvalid(errors)

    external_files.download_content_many(model_files, description="wake word model(s)")
    return config


def _reject_vad_wake_words(config: ConfigType) -> ConfigType:
    """The voice activity model gates the wake words, so it cannot be one of them."""
    for index, model_parameters in enumerate(config[CONF_MODELS]):
        manifest, _ = _model_config_to_manifest_data(model_parameters[CONF_MODEL])
        if manifest[KEY_WAKE_WORD] == "vad":
            raise cv.Invalid(
                f"A voice activity model goes under {CONF_VAD}, not under {CONF_MODELS}",
                path=[CONF_MODELS, index],
            )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TFLiteWakeWord),
            cv.GenerateID(CONF_ENGINE_ID): cv.declare_id(AudioEngine),
            cv.Optional(
                CONF_MICROPHONE, default={}
            ): microphone.microphone_source_schema(
                min_bits_per_sample=16,
                max_bits_per_sample=16,
                min_channels=1,
                max_channels=1,
            ),
            cv.Required(CONF_MODELS): cv.All(
                cv.ensure_list(cv.maybe_simple_value(MODEL_SCHEMA, key=CONF_MODEL)),
                cv.Length(min=1),
            ),
            cv.Optional(CONF_ON_WAKE_WORD_DETECTED): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_VAD): _maybe_empty_vad_schema,
            cv.Optional(CONF_STOP_AFTER_DETECTION, default=True): cv.boolean,
            cv.Optional(CONF_TASK_CORE, default=-1): cv.int_range(min=-1, max=1),
            cv.Optional(CONF_PREFER_INTERNAL_RAM, default=False): cv.boolean,
            cv.Optional(CONF_RING_BUFFER_DURATION): RING_BUFFER_DURATION_SCHEMA,
            cv.Optional(CONF_TASK_STACK_IN_PSRAM): psram.validate_task_stack_in_psram,
            cv.Optional(CONF_MODEL): cv.invalid(
                f"The {CONF_MODEL} parameter has moved to be a list element under the {CONF_MODELS} parameter."
            ),
            cv.Optional(CONF_PROBABILITY_CUTOFF): cv.invalid(
                f"The {CONF_PROBABILITY_CUTOFF} parameter has moved to be a list element under the {CONF_MODELS} parameter."
            ),
            cv.Optional(CONF_SLIDING_WINDOW_AVERAGE_SIZE): cv.invalid(
                f"The {CONF_SLIDING_WINDOW_AVERAGE_SIZE} parameter has been renamed to {CONF_SLIDING_WINDOW_SIZE} and moved to be a list element under the {CONF_MODELS} parameter."
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _download_http_models,
    _reject_vad_wake_words,
)


def _load_model_data(manifest_path: Path):
    try:
        with manifest_path.open(encoding="utf-8") as f:
            manifest = json.load(f)
    except (OSError, ValueError) as err:
        raise cv.Invalid(f"Could not read the manifest {manifest_path}: {err}") from err
    if not isinstance(manifest, dict):
        raise cv.Invalid(f"The manifest {manifest_path} must contain a JSON object")

    manifest = _validate_manifest_version(manifest)

    model_path = manifest_path.parent / manifest[CONF_MODEL]
    if not model_path.is_file():
        raise cv.Invalid(
            f"Model file {model_path} named by {manifest_path} does not exist"
        )

    if manifest.get(KEY_VERSION) == 1:
        manifest = _convert_manifest_v1_to_v2(manifest)

    return manifest, model_path


def _model_config_to_manifest_data(model_config):
    if model_config[CONF_TYPE] == TYPE_GIT:
        # compute path to model file
        key = f"{model_config[CONF_URL]}@{model_config.get(CONF_REF)}"
        base_dir = Path(CORE.data_dir) / DOMAIN
        h = hashlib.new("sha256")
        h.update(key.encode())
        file: Path = base_dir / h.hexdigest()[:8] / model_config[CONF_FILE]

    elif model_config[CONF_TYPE] == TYPE_LOCAL:
        file = Path(model_config[CONF_PATH])

    elif model_config[CONF_TYPE] == TYPE_HTTP:
        file = _compute_local_file_path(model_config) / "manifest.json"

    else:
        raise ValueError(f"Unsupported config type: {model_config[CONF_TYPE]}")

    return _load_model_data(file)


def _model_entries(config: ConfigType) -> list[ConfigType]:
    """The VAD model first, so the engine updates it before the models it gates."""
    entries = []
    if (vad := config.get(CONF_VAD)) is not None:
        entries.append(vad)
    entries.extend(config[CONF_MODELS])
    return entries


def _runtime_config(model_parameters: ConfigType) -> ConfigType:
    """The tflite_micro_runtime entry of one model: its file, data id and arena seed."""
    manifest, model_path = _model_config_to_manifest_data(model_parameters[CONF_MODEL])
    return {
        CONF_ID: model_parameters[CONF_DETECTOR_ID],
        CONF_MODEL: {CONF_TYPE: TYPE_LOCAL, CONF_PATH: str(model_path)},
        CONF_RAW_DATA_ID: model_parameters[CONF_RAW_DATA_ID],
        CONF_TENSOR_ARENA_SIZE: manifest[KEY_MICRO][CONF_TENSOR_ARENA_SIZE],
        CONF_COMPRESSED: False,
        CONF_DEBUG: False,
    }


def _models_validate(config: ConfigType) -> ConfigType:
    """Check each model's tensors and operators, and record it for the runtime build."""
    for model_parameters in _model_entries(config):
        runtime_config = _runtime_config(model_parameters)
        model_path = Path(runtime_config[CONF_MODEL][CONF_PATH])
        validate_model_io(
            model_path,
            model_parameters.get(CONF_OUTPUT_INDEX, 0),
            model_parameters.get(CONF_INFERENCE_INTERVAL),
        )
        runtime_final_validate(runtime_config)
    return config


def _feature_step_size_validate(config):
    features_step_size = None

    for model_parameters in _model_entries(config):
        model_config = model_parameters.get(CONF_MODEL)
        manifest, _ = _model_config_to_manifest_data(model_config)

        model_step_size = manifest[KEY_MICRO][CONF_FEATURE_STEP_SIZE]

        if features_step_size is None:
            features_step_size = model_step_size
        elif features_step_size != model_step_size:
            raise cv.Invalid("Cannot load models with different features step sizes")

    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(
                CONF_MICROPHONE
            ): microphone.final_validate_microphone_source_schema(
                "tflite_wake_word", sample_rate=16000
            ),
        },
        extra=cv.ALLOW_EXTRA,
    ),
    lambda config: validate_task_core(config, DOMAIN),
    _feature_step_size_validate,
    _models_validate,
)


async def _declare_detector(
    model_parameters: ConfigType,
    manifest: dict,
    engine: cg.MockObj,
    prefer_internal_ram: bool,
) -> cg.MockObj:
    """Create the tflite_audio detector that runs one model on the engine's task."""
    detector, _ = await declare_model(_runtime_config(model_parameters))
    # The engine's task loads the model, with resource variables of its own.
    cg.add(detector.set_defer_load(True))
    cg.add(detector.set_engine(engine))
    cg.add(engine.add_model(detector))
    cg.add(detector.set_wake_word(manifest[KEY_WAKE_WORD]))
    probability_cutoff = model_parameters.get(
        CONF_PROBABILITY_CUTOFF, manifest[KEY_MICRO][CONF_PROBABILITY_CUTOFF]
    )
    # The detector compares quantized probabilities, 0-255.
    cg.add(detector.set_probability_cutoff(int(probability_cutoff * 255)))
    cg.add(
        detector.set_sliding_window_size(
            model_parameters.get(
                CONF_SLIDING_WINDOW_SIZE, manifest[KEY_MICRO][CONF_SLIDING_WINDOW_SIZE]
            )
        )
    )
    # This component stops detection itself, for every model at once.
    cg.add(detector.set_stop_after_detection(False))
    if output_index := model_parameters.get(CONF_OUTPUT_INDEX):
        cg.add(detector.set_output_index(output_index))
    if (interval := model_parameters.get(CONF_INFERENCE_INTERVAL)) is not None:
        cg.add(detector.set_inference_interval(interval))
    if prefer_internal_ram:
        cg.add(detector.set_arena_prefer_internal(True))
    return detector


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    engine = cg.new_Pvariable(config[CONF_ENGINE_ID])
    await setup_engine(engine, config, config.get(CONF_TASK_STACK_IN_PSRAM, False))

    entries = _model_entries(config)
    init_models(engine, config[CONF_ENGINE_ID], len(entries))
    # Every entry but the voice activity model is a wake word.
    cg.add(var.init_wake_word_models(len(entries) - (CONF_VAD in config)))

    feature_step_size = 10
    vad_detector = None
    first_wake_word = True
    for model_parameters in entries:
        manifest, _ = _model_config_to_manifest_data(model_parameters[CONF_MODEL])
        feature_step_size = manifest[KEY_MICRO][CONF_FEATURE_STEP_SIZE]
        detector = await _declare_detector(
            model_parameters, manifest, engine, config[CONF_PREFER_INTERNAL_RAM]
        )
        if model_parameters is config.get(CONF_VAD):
            cg.add(var.set_vad_model(detector))
            cg.add(detector.set_gate_only(True))
            vad_detector = detector
            continue
        if vad_detector is not None:
            cg.add(detector.set_gate(vad_detector))
        # Only the first wake word is enabled by default. After the first boot, the enabled state is saved to flash.
        wake_word_model = cg.new_Pvariable(
            model_parameters[CONF_ID],
            str(model_parameters[CONF_ID]),
            detector,
            manifest[KEY_WAKE_WORD],
            first_wake_word,
            model_parameters[CONF_INTERNAL],
        )
        first_wake_word = False
        cg.add(var.add_wake_word_model(wake_word_model))

    cg.add(engine.set_features_step_size(feature_step_size))
    cg.add(var.set_stop_after_detection(config[CONF_STOP_AFTER_DETECTION]))

    if on_wake_word_detection_config := config.get(CONF_ON_WAKE_WORD_DETECTED):
        cg.add(
            var.set_on_wake_word_detected(
                await automation.build_trigger_callback(
                    [(cg.std_string, "wake_word")],
                    on_wake_word_detection_config,
                    params=[
                        (cg.std_string.operator("const").operator("ref"), "wake_word")
                    ],
                )
            )
        )


ACTION_SCHEMA = cv.Schema({cv.GenerateID(): cv.use_id(TFLiteWakeWord)})

automation.register_apply_action(
    "tflite_wake_word.start",
    ACTION_SCHEMA,
    automation.ApplyCall("start()"),
)
automation.register_apply_action(
    "tflite_wake_word.stop",
    ACTION_SCHEMA,
    automation.ApplyCall("stop()"),
)
automation.register_apply_condition(
    "tflite_wake_word.is_running", ACTION_SCHEMA, "is_running()"
)


MODEL_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(WakeWordModel),
    }
)

automation.register_apply_action(
    "tflite_wake_word.enable_model",
    MODEL_ACTION_SCHEMA,
    automation.ApplyCall("enable()"),
)
automation.register_apply_action(
    "tflite_wake_word.disable_model",
    MODEL_ACTION_SCHEMA,
    automation.ApplyCall("disable()"),
)
automation.register_apply_condition(
    "tflite_wake_word.model_is_enabled",
    MODEL_ACTION_SCHEMA,
    "is_enabled()",
)
