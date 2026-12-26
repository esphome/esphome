"""Load and run ESP-DL (.espdl) models.

The ESP-DL counterpart of tflite_micro_runtime, for models quantized and
exported with esp-ppq. It shares the model sources, the output processing and
the invoke lock of the TFLite components.
"""

import logging
import re

from esphome import automation
import esphome.codegen as cg
from esphome.components import esp32
from esphome.components.tflite_model_source import (
    MODEL_SOURCE_SCHEMA,
    resolve_model_source,
)
from esphome.components.tflite_output_processor import (
    CONF_OUTPUT_PROCESSING,
    CONF_SCALE_FACTOR,
    OUTPUT_PROCESSING,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEBUG,
    CONF_ID as CONF_ID,
    CONF_MODEL,
    CONF_RAW_DATA_ID,
    CONF_TYPE,
)
from esphome.core import HexInt
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["tflite_invoke_lock", "tflite_model_source", "tflite_output_processor"]
MULTI_CONF = True
# espdl_image loads this component without an entry of its own.
MULTI_CONF_NO_DEFAULT = True

DOMAIN = "espdl_runtime"
ESP_DL_VERSION = "3.3.18"
MODEL_SUFFIX = ".espdl"
# Magic of a single model, format versions 1 and 2. The next word of the header
# is nonzero for an encrypted model.
MODEL_MAGICS = (b"EDL1", b"EDL2")
HEADER_SIZE = 16
# esp-ppq stores the weights in the order the target chip's kernels read them and
# tags each with its layout: blocks of channels for the chips with SIMD kernels,
# plain for the others.
BLOCK_LAYOUT = re.compile(rb"layout ==> \(N/(?:8|16)\)")
PLAIN_LAYOUT = re.compile(rb"layout ==> (?:NHWC|HWCN)")
# The chips ESP-DL supports, by the kernels it builds for them (its CMakeLists.txt)
BLOCK_LAYOUT_VARIANTS = ("ESP32S3", "ESP32P4", "ESP32S31")
PLAIN_LAYOUT_VARIANTS = (
    "ESP32",
    "ESP32S2",
    "ESP32C2",
    "ESP32C3",
    "ESP32C5",
    "ESP32C6",
)

CONF_MAX_INTERNAL_SIZE = "max_internal_size"
CONF_ON_RESULT = "on_result"
CONF_PARAM_COPY = "param_copy"

espdl_runtime_ns = cg.esphome_ns.namespace("espdl_runtime")
EspdlRuntime = espdl_runtime_ns.class_("EspdlRuntime", cg.Component)

PER_MODEL_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(EspdlRuntime),
        cv.Required(CONF_MODEL): MODEL_SOURCE_SCHEMA,
        cv.GenerateID(CONF_RAW_DATA_ID): cv.declare_id(cg.uint8),
        cv.Optional(CONF_OUTPUT_PROCESSING, default="argmax"): cv.enum(
            OUTPUT_PROCESSING, lower=True
        ),
        cv.Optional(CONF_SCALE_FACTOR, default=1.0): cv.float_range(min=0.1, max=100.0),
        # Internal RAM ESP-DL may use for tensors when the board has PSRAM
        cv.Optional(CONF_MAX_INTERNAL_SIZE, default=0): cv.int_range(min=0),
        # false keeps the weights in flash: less RAM, slower
        cv.Optional(CONF_PARAM_COPY, default=True): cv.boolean,
        cv.Optional(CONF_DEBUG, default=False): cv.boolean,
        cv.Optional(CONF_ON_RESULT): automation.validate_automation({}),
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def _check_header(data: bytes) -> None:
    if data[:4] not in MODEL_MAGICS or len(data) < HEADER_SIZE:
        raise cv.Invalid(
            f"Not an ESP-DL model: expected an {MODEL_SUFFIX} file",
            path=[CONF_MODEL],
        )
    if int.from_bytes(data[4:8], "little") != 0:
        raise cv.Invalid("Encrypted ESP-DL models are not supported", path=[CONF_MODEL])


def _check_chip(data: bytes, variant: str) -> None:
    """Reject a model exported for another kind of chip.

    ESP-DL does not notice: it reads the weights in the wrong order and returns
    the same wrong class for any input.
    """
    if variant not in BLOCK_LAYOUT_VARIANTS + PLAIN_LAYOUT_VARIANTS:
        raise cv.Invalid(f"ESP-DL does not support the {variant}")
    if variant in BLOCK_LAYOUT_VARIANTS and PLAIN_LAYOUT.search(data):
        exported_for = "a chip such as the ESP32"
    elif variant in PLAIN_LAYOUT_VARIANTS and BLOCK_LAYOUT.search(data):
        exported_for = "the ESP32-S3 or ESP32-P4"
    else:
        return
    raise cv.Invalid(
        f"This model was exported for {exported_for}, not for the {variant}. "
        f"Use the {MODEL_SUFFIX} file exported for this chip",
        path=[CONF_MODEL],
    )


def final_validate(config: ConfigType) -> None:
    """Check the model once every component has validated.

    A component with its own entry for a model, such as espdl_image, points its
    ``FINAL_VALIDATE_SCHEMA`` here.
    """
    if config[CONF_MODEL][CONF_TYPE] == "filesystem":
        raise cv.Invalid(
            "A model read from a filesystem is not supported", path=[CONF_MODEL]
        )
    # The minimum of the ESP-DL library
    if esp32.idf_version() < cv.Version(5, 4, 0):
        raise cv.Invalid("ESP-DL requires ESP-IDF 5.4 or newer")
    _, data = resolve_model_source(config)
    _check_header(data)
    _check_chip(data, esp32.get_esp32_variant())


FINAL_VALIDATE_SCHEMA = final_validate


async def declare_model(config: ConfigType) -> cg.MockObj:
    """Create and configure the runtime for one model."""
    cg.add_define("USE_ESPDL_RUNTIME")
    _, data = resolve_model_source(config)
    # ESP-DL reads the flatbuffer in place, so it must be 16-byte aligned.
    prog_arr = cg.progmem_array(
        config[CONF_RAW_DATA_ID], [HexInt(x) for x in data], align=16
    )
    var = await cg.new_component(config, prog_arr, len(data))
    cg.add(var.set_output_processing(config[CONF_OUTPUT_PROCESSING]))
    cg.add(var.set_scale_factor(config[CONF_SCALE_FACTOR]))
    cg.add(var.set_max_internal_size(config[CONF_MAX_INTERNAL_SIZE]))
    cg.add(var.set_param_copy(config[CONF_PARAM_COPY]))
    if config[CONF_DEBUG]:
        cg.add_define("USE_ESPDL_RUNTIME_DEBUG")
        cg.add(var.set_debug(True))
    for conf in config.get(CONF_ON_RESULT, []):
        await automation.build_callback_automation(
            var,
            "add_on_result_callback",
            [(cg.float_, "x"), (cg.float_, "confidence")],
            conf,
        )
    esp32.add_idf_component(name="espressif/esp-dl", ref=ESP_DL_VERSION)
    return var


async def to_code(config: ConfigType) -> None:
    await declare_model(config)
