"""Run a TensorFlow Lite model that the device downloads into PSRAM only while it is needed.

A component calls ``run()``: the model is downloaded over HTTP(S), processes one or more
inputs and is freed again, together with its tensor arena. The build reads the same model for
its checksum, operators and arena estimate; the model itself does not go into the firmware.
"""

from pathlib import Path
from urllib.parse import urlparse, urlunparse
import zlib

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32, psram
from esphome.components.http_request import CONF_HTTP_REQUEST_ID, HttpRequestComponent
from esphome.components.tflite_micro_runtime import (
    DOMAIN as RUNTIME_DOMAIN,
    final_validate as final_validate_model,
)
from esphome.components.tflite_model_io.model_reader import estimate_tensor_arena
from esphome.components.tflite_model_source import (
    datasize_to_bytes,
    resolve_model_source,
)
from esphome.components.tflite_model_source.model_source import MODEL_SUFFIX, TYPE_HTTP
from esphome.components.tflite_op_processor import add_model_operator_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_DATA,
    CONF_FILE,
    CONF_ID,
    CONF_MODEL,
    CONF_ON_ERROR,
    CONF_PATH,
    CONF_TYPE,
    CONF_URL,
    TYPE_LOCAL,
)
from esphome.core import CORE, ID
from esphome.cpp_generator import TemplateArgsType
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_http_runtime"

AUTO_LOAD = ["tflite_micro_runtime"]
DEPENDENCIES = ["esp32", "http_request", "psram"]
MULTI_CONF = True

CONF_ON_RESULT = "on_result"
CONF_TENSOR_ARENA_SIZE = "tensor_arena_size"

tflite_http_runtime_ns = cg.esphome_ns.namespace("tflite_http_runtime")
TFLiteHttpRuntime = tflite_http_runtime_ns.class_("TFLiteHttpRuntime", cg.Component)
RunAction = tflite_http_runtime_ns.class_("RunAction", automation.Action)
InputSpan = cg.std_ns.class_("span").template(cg.uint8.operator("const"))


def _validate_model_url(value: object) -> str:
    value = cv.url(value)
    parsed = urlparse(value)
    if parsed.scheme not in ("http", "https"):
        raise cv.Invalid("The URL must start with http:// or https://")
    if parsed.hostname == "github.com" and "/blob/" in parsed.path:
        # The link of the web page that shows the file; the file itself is served here.
        parsed = parsed._replace(
            netloc="raw.githubusercontent.com",
            path=parsed.path.replace("/blob/", "/", 1),
        )
        value = urlunparse(parsed)
    if not parsed.path.lower().endswith(MODEL_SUFFIX):
        raise cv.Invalid(f"The URL must point at a {MODEL_SUFFIX} file")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TFLiteHttpRuntime),
            cv.GenerateID(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.Required(CONF_URL): _validate_model_url,
            # The same model on the build machine; downloaded from the URL when unset.
            cv.Optional(CONF_FILE): cv.All(cv.file_, cv.string),
            # Where the device starts measuring; only for a model that cannot be estimated.
            cv.Optional(CONF_TENSOR_ARENA_SIZE): cv.All(
                datasize_to_bytes, cv.Range(min=8 * 1024, max=32 * 1024 * 1024)
            ),
            cv.Optional(CONF_ON_RESULT): automation.validate_synchronous_automation(
                CONF_ON_RESULT, "the output"
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def _build_model(config: ConfigType) -> ConfigType:
    """The model on the build machine, in the form the runtime's helpers read."""
    if (file := config.get(CONF_FILE)) is not None:
        source = {CONF_TYPE: TYPE_LOCAL, CONF_PATH: file}
    else:
        source = {CONF_TYPE: TYPE_HTTP, CONF_URL: config[CONF_URL]}
    return {CONF_MODEL: source}


def _arena_seed(model_path: Path) -> int:
    """Where the device starts measuring the arena.

    The general estimate reserves over twice the peak, which for a model of a few MB
    can exceed the free PSRAM. A seed that is too small is retried larger.
    """
    estimate = estimate_tensor_arena(model_path)
    return estimate.peak_activation_bytes * 9 // 8 + estimate.tensor_count * 1024


def _final_validate(config: ConfigType) -> None:
    if not psram.is_enabled():
        raise cv.Invalid("The model is kept in PSRAM; enable psram:")
    handler = fv.full_config.get().get("tflite_memory_handler") or {}
    if handler.get("arena_location") == "internal":
        raise cv.Invalid(
            "The tensor arena is kept in PSRAM; remove arena_location: internal from "
            "tflite_memory_handler"
        )
    model = _build_model(config)
    # Checks the operators, and records the model for the operator defines of the build.
    final_validate_model(model)
    if CONF_TENSOR_ARENA_SIZE not in config:
        try:
            _arena_seed(resolve_model_source(model)[0])
        except ValueError as err:
            raise cv.Invalid(f"{err}. Set {CONF_TENSOR_ARENA_SIZE}") from err


FINAL_VALIDATE_SCHEMA = _final_validate


def _validate_synchronous(actions: ConfigType) -> ConfigType:
    if automation.has_non_synchronous_actions(actions):
        raise cv.Invalid(
            f"Actions that wait (delay, wait_until, script.wait, ...) are not allowed in "
            f"{CONF_ON_ERROR}: the actions after this one would not wait for them"
        )
    return actions


@automation.register_action(
    "tflite_http_runtime.run",
    RunAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(TFLiteHttpRuntime),
            cv.Required(CONF_DATA): cv.returning_lambda,
            cv.Optional(CONF_ON_ERROR): cv.All(
                automation.validate_action_list, _validate_synchronous
            ),
        }
    ),
    synchronous=False,
)
async def run_action_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> cg.MockObj:
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_data(await cg.templatable(config[CONF_DATA], args, InputSpan)))
    if on_error := config.get(CONF_ON_ERROR):
        actions = await automation.build_action_list(on_error, template_arg, args)
        cg.add(var.add_on_error(actions))
    return var


def _add_build_settings() -> None:
    """What the runtime emits for a model of its own; every call is idempotent."""
    cg.add_define("USE_TFLITE_MICRO_HELPER")
    # Builds the HTTP(S) loader of tflite_model_loader.
    cg.add_define("USE_TFLITE_MODEL_DOWNLOAD")
    cg.add_build_flag("-DTF_LITE_STATIC_MEMORY")
    cg.add_build_flag("-DTF_LITE_DISABLE_X86_NEON")
    cg.add_build_flag("-DESP_NN")
    cg.add_build_flag("-DOPTIMIZED_KERNEL=esp_nn")
    esp32.add_idf_component(name="espressif/esp-tflite-micro", ref="1.4.4")
    esp32.add_idf_component(name="espressif/esp-nn", ref="1.6.0")
    # The defines are build-wide, so they cover the models of every TFLite entry.
    add_model_operator_defines(CORE.data[RUNTIME_DOMAIN].paths)


async def to_code(config: ConfigType) -> None:
    _add_build_settings()
    model_path, model_data = resolve_model_source(_build_model(config))
    var = cg.new_Pvariable(
        config[CONF_ID],
        await cg.get_variable(config[CONF_HTTP_REQUEST_ID]),
        config[CONF_URL],
        zlib.crc32(model_data),
        config.get(CONF_TENSOR_ARENA_SIZE) or _arena_seed(model_path),
    )
    await cg.register_component(var, config)
    for conf in config.get(CONF_ON_RESULT, []):
        await automation.build_callback_automation(
            var, "add_on_result_callback", [], conf
        )
