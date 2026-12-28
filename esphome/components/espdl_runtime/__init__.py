"""Load and run ESP-DL (.espdl) models.

The ESP-DL counterpart of tflite_micro_runtime, for models quantized and
exported with esp-ppq. It shares the model sources, the output processing and
the invoke lock of the TFLite components.
"""

from collections.abc import Iterator
import logging
from pathlib import Path
import re
import struct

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
# The first format version has no padding word after the payload length
EDL1_HEADER_SIZE = 12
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

# Optional entry of the model's metadata_props: the target given to esp-ppq,
# which the file does not record by itself
TARGET_PROPERTY = "espdl_target"
# Without that entry, the target a file name ends with: digit_v4_esp32p4.espdl
TARGET_IN_NAME = re.compile(
    rf"(?:^|[_.-])(esp32(?:[chps]\d{{1,2}})?){re.escape(MODEL_SUFFIX)}$", re.IGNORECASE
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


def _payload(data: bytes) -> bytes:
    """Return the flatbuffer of a model, of the length its header declares.

    ESP-DL trusts that length and would read past the end of a truncated file.
    """
    start = EDL1_HEADER_SIZE if data[:4] == b"EDL1" else HEADER_SIZE
    size = int.from_bytes(data[8:12], "little")
    if not 0 < size <= len(data) - start:
        raise cv.Invalid(
            f"The ESP-DL model is empty or truncated: {max(len(data) - start, 0)} "
            f"bytes follow the header, which declares {size}",
            path=[CONF_MODEL],
        )
    return data[start : start + size]


class _Flatbuffer:
    """Reads what the checks need from a model, after ESP-DL's espdl.fbs.

    Raises struct.error for a payload that is not a flatbuffer.
    """

    def __init__(self, payload: bytes) -> None:
        self._payload = payload

    def _read(self, fmt: str, pos: int) -> int:
        # unpack_from would take a negative position from the end
        if pos < 0:
            raise struct.error("position before the start of the model")
        return struct.unpack_from(fmt, self._payload, pos)[0]

    def _follow(self, pos: int) -> int:
        return pos + self._read("<I", pos)

    def root(self) -> int:
        return self._follow(0)

    def field(self, table: int, index: int) -> int | None:
        """Position of what a field of a table points at, None when it is absent."""
        vtable = table - self._read("<i", table)
        slot = 4 + 2 * index
        if slot >= self._read("<H", vtable):
            return None
        offset = self._read("<H", vtable + slot)
        return self._follow(table + offset) if offset else None

    def length(self, vector: int) -> int:
        return self._read("<I", vector)

    def tables(self, table: int, index: int) -> Iterator[int]:
        """The tables of a vector field."""
        if (vector := self.field(table, index)) is None:
            return
        for i in range(self.length(vector)):
            yield self._follow(vector + 4 + 4 * i)

    def string(self, table: int, index: int) -> str:
        if (pos := self.field(table, index)) is None:
            return ""
        start = pos + 4
        return self._payload[start : start + self.length(pos)].decode(errors="replace")


def _has_per_channel_weights(payload: bytes) -> bool:
    """Whether any weight of the model has an exponent per channel."""
    model = _Flatbuffer(payload)
    # Model.graph.initializer[].exponents
    if (graph := model.field(model.root(), 7)) is None:
        raise struct.error("the model has no graph")
    return any(
        (exponents := model.field(tensor, 13)) is not None
        and model.length(exponents) > 1
        for tensor in model.tables(graph, 2)
    )


def _export_target(payload: bytes) -> str | None:
    """The target in the model's metadata, None for a model that records none."""
    model = _Flatbuffer(payload)
    # Model.metadata_props[], each a key and a value
    for entry in model.tables(model.root(), 8):
        if model.string(entry, 0) == TARGET_PROPERTY:
            return model.string(entry, 1).lower()
    return None


def _target_in_name(name: str) -> str | None:
    match = TARGET_IN_NAME.search(name)
    return match[1].lower() if match else None


def _targets_of(variant: str) -> tuple[str, ...]:
    """The targets, recorded or in a file name, whose exports suit a chip."""
    if variant == "ESP32S3":
        return ("esp32s3",)
    # ESP-DL quantizes these two the same way
    if variant in ("ESP32P4", "ESP32S31"):
        return ("esp32p4", "esp32s31")
    # The chips without SIMD kernels share one export, of the esp-ppq target "c"
    return ("c", *(plain.lower() for plain in PLAIN_LAYOUT_VARIANTS))


def _check_chip(data: bytes, variant: str, name: str = "") -> None:
    """Reject a model exported for another kind of chip.

    ESP-DL does not notice: it reads the weights in the wrong order and returns
    the same wrong class for any input.
    """
    if variant not in BLOCK_LAYOUT_VARIANTS + PLAIN_LAYOUT_VARIANTS:
        raise cv.Invalid(f"ESP-DL does not support the {variant}")
    payload = _payload(data)
    try:
        per_channel = _has_per_channel_weights(payload)
        target = _export_target(payload)
    except struct.error as err:
        raise cv.Invalid(
            "The ESP-DL model is damaged: its contents cannot be read",
            path=[CONF_MODEL],
        ) from err
    # What the model records wins over what its file is called
    if target is not None:
        source = "esp-ppq target"
    else:
        target, source = _target_in_name(name), "file name target"
    if target is not None and target not in _targets_of(variant):
        exported_for = f"the {source} '{target}'"
    elif variant in BLOCK_LAYOUT_VARIANTS and PLAIN_LAYOUT.search(data):
        exported_for = "a chip such as the ESP32"
    elif variant in PLAIN_LAYOUT_VARIANTS and BLOCK_LAYOUT.search(data):
        exported_for = "the ESP32-S3 or ESP32-P4"
    # The ESP32-S3 reads blocks like the ESP32-P4, but its kernels refuse an
    # exponent per channel, which newer esp-ppq writes for the ESP32-P4
    elif variant == "ESP32S3" and per_channel:
        exported_for = "a chip such as the ESP32-P4"
    else:
        if target is not None:
            return
        per_channel_chip = variant in ("ESP32P4", "ESP32S31")
        # Only per-channel weights identify an export without a layout tag
        if not (
            PLAIN_LAYOUT.search(data)
            or BLOCK_LAYOUT.search(data)
            or (per_channel_chip and per_channel)
        ):
            _LOGGER.warning(
                "Could not verify which chip this ESP-DL model was exported for, "
                "so it may not work on the %s. To record the target in the model, "
                "pass metadata_props={'%s': '%s'} to esp-ppq",
                variant,
                TARGET_PROPERTY,
                variant.lower(),
            )
        # An ESP32-S3 export loads on these too and only rounds differently.
        # Not an error: older esp-ppq writes one exponent per tensor for them.
        elif per_channel_chip and not per_channel:
            _LOGGER.warning(
                "The weights of this ESP-DL model have one exponent per tensor. If "
                "it was exported for the ESP32-S3, export it for the %s. To record "
                "the target in the model, pass metadata_props={'%s': '%s'} to esp-ppq",
                variant,
                TARGET_PROPERTY,
                variant.lower(),
            )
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
    path, data = resolve_model_source(config)
    _check_header(data)
    _payload(data)
    _check_chip(data, esp32.get_esp32_variant(), Path(path).name)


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
