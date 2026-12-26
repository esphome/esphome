"""Image input pipeline for tflite_micro_runtime.

The model's input tensor supplies the geometry; the YAML values override it. The
pipeline fills the tensor from an RGB888 frame, applying the channel order,
normalization and inversion the model was trained with.
"""

import logging
from pathlib import Path

import esphome.codegen as cg
from esphome.components.tflite_micro_runtime import (
    CONF_PIPELINE_ID,
    PER_MODEL_SCHEMA,
    declare_model,
    final_validate,
)
from esphome.components.tflite_model_io.model_reader import TensorSpec, read_model_io
from esphome.components.tflite_model_source import resolve_model_source
from esphome.components.tflite_output_processor import (
    CONF_DECODER_ID,
    CONF_OUTPUT_PROCESSING,
    CONF_SCALE_FACTOR,
    OUTPUT_PROCESSING,
)
import esphome.config_validation as cv
from esphome.const import CONF_DEBUG, CONF_INVERT
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_image"

# The runtime is loaded for the model; only this component appears in the YAML.
AUTO_LOAD = ["tflite_image_fill", "tflite_micro_runtime"]
MULTI_CONF = True
# Detection, segmentation and pose auto-load this component without an entry of their own.
MULTI_CONF_NO_DEFAULT = True

CLASSIFIER_TYPES = ("float32", "uint8", "int8")
CONF_INPUT_TYPE = "input_type"
CONF_INPUT_CHANNELS = "input_channels"
CONF_INPUT_WIDTH = "input_width"
CONF_INPUT_HEIGHT = "input_height"
CONF_INPUT_ORDER = "input_order"
CONF_NORMALIZE = "normalize"
CONF_FRAME_WIDTH = "frame_width"
CONF_FRAME_HEIGHT = "frame_height"
CONF_MEAN = "mean"
CONF_STD = "std"

# (mean, std) on the 0-255 pixel scale
RAW_PIXELS = (0.0, 1.0)
ZERO_TO_ONE = (0.0, 255.0)
MINUS_ONE_TO_ONE = (127.5, 127.5)

tflite_image_ns = cg.esphome_ns.namespace("tflite_image")
ImageInputPipeline = tflite_image_ns.class_("ImageInputPipeline")
ChannelOrder = tflite_image_ns.enum("ChannelOrder", is_class=True)

output_ns = cg.esphome_ns.namespace("tflite_output_processor")
ClassificationDecoder = output_ns.class_("ClassificationDecoder")

CHANNEL_ORDERS = {
    "RGB": ChannelOrder.CHANNEL_ORDER_RGB,
    "BGR": ChannelOrder.CHANNEL_ORDER_BGR,
    "GRAY": ChannelOrder.CHANNEL_ORDER_GRAY,
}
INPUT_TYPES = {"uint8", "int8", "float32"}

# The frame preprocessing every image-based kind shares; each kind adds its decoder.
FRAME_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_INPUT_TYPE): cv.one_of(*INPUT_TYPES, lower=True),
        cv.Optional(CONF_INPUT_CHANNELS): cv.one_of(1, 3),
        cv.Optional(CONF_INPUT_WIDTH): cv.int_range(min=8, max=512),
        cv.Optional(CONF_INPUT_HEIGHT): cv.int_range(min=8, max=512),
        cv.Optional(CONF_INPUT_ORDER): cv.enum(CHANNEL_ORDERS, upper=True),
        cv.Optional(CONF_FRAME_WIDTH): cv.int_range(min=8, max=4096),
        cv.Optional(CONF_FRAME_HEIGHT): cv.int_range(min=8, max=4096),
        cv.Optional(CONF_NORMALIZE): cv.boolean,
        cv.Optional(CONF_MEAN): cv.float_range(min=0.0, max=255.0),
        cv.Optional(CONF_STD): cv.float_range(min=0.0, max=255.0, min_included=False),
        cv.Optional(CONF_INVERT): cv.boolean,
        cv.GenerateID(CONF_PIPELINE_ID): cv.declare_id(ImageInputPipeline),
    }
)

IMAGE_SCHEMA = FRAME_SCHEMA.extend(
    {
        cv.Optional(CONF_OUTPUT_PROCESSING, default="argmax"): cv.enum(
            OUTPUT_PROCESSING, lower=True
        ),
        cv.Optional(CONF_SCALE_FACTOR, default=1.0): cv.float_range(min=0.1, max=100.0),
        cv.GenerateID(CONF_DECODER_ID): cv.declare_id(ClassificationDecoder),
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(IMAGE_SCHEMA).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def _quantized_range(tensor: TensorSpec) -> tuple[float, float] | None:
    """The real values a quantized input can hold; None for a float input."""
    if tensor.type == "float32":
        return None
    lowest, highest = (0, 255) if tensor.type == "uint8" else (-128, 127)
    return (
        (lowest - tensor.zero_point) * tensor.scale,
        (highest - tensor.zero_point) * tensor.scale,
    )


def _model_normalization(tensor: TensorSpec) -> tuple[float, float]:
    """The (mean, std) an input's quantization implies; raw pixels when it implies none."""
    if (limits := _quantized_range(tensor)) is not None:
        low, high = limits
        if abs(high - 1.0) <= 0.1:
            if abs(low) <= 0.1:
                return ZERO_TO_ONE
            if abs(low + 1.0) <= 0.1:
                return MINUS_ONE_TO_ONE
    return RAW_PIXELS


def _normalization(entry: ConfigType, tensor: TensorSpec) -> tuple[float, float]:
    """The (mean, std) of the YAML values, or else of the model's input."""
    explicit = CONF_MEAN in entry or CONF_STD in entry
    if (normalize := entry.get(CONF_NORMALIZE)) is not None:
        if explicit:
            raise cv.Invalid(
                f"Set either {CONF_NORMALIZE} or {CONF_MEAN} and {CONF_STD}"
            )
        return ZERO_TO_ONE if normalize else RAW_PIXELS
    if explicit:
        return entry.get(CONF_MEAN, 0.0), entry.get(CONF_STD, 1.0)
    return _model_normalization(tensor)


def resolve_image_config(entry: ConfigType, model_path: Path) -> ConfigType:
    """The image configuration: the model's input tensor, then the YAML values."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    if not model_io.outputs:
        raise cv.Invalid(
            f"Model '{Path(str(model_path)).name}' declares no output tensor"
        )
    if (
        len(model_io.inputs) != 1
        or len(model_io.inputs[0].shape) != 4
        or model_io.inputs[0].shape[0] != 1
    ):
        raise cv.Invalid(
            f"Model '{Path(str(model_path)).name}' does not declare the "
            f"[1, height, width, channels] image input tensor an image model needs"
        )
    tensor = model_io.inputs[0]
    shape = tensor.shape
    if shape[3] not in (1, 3) or shape[1] <= 0 or shape[2] <= 0:
        raise cv.Invalid(
            f"Model '{Path(str(model_path)).name}' declares the input {list(shape)}; "
            f"the image pipeline fills one or three channels"
        )
    if tensor.type not in INPUT_TYPES:
        raise cv.Invalid(
            f"Model '{Path(str(model_path)).name}' declares the input type "
            f"'{tensor.type}', which the image pipeline cannot fill"
        )
    values = {
        CONF_INPUT_TYPE: tensor.type,
        CONF_INPUT_CHANNELS: shape[3],
        CONF_INPUT_WIDTH: shape[2],
        CONF_INPUT_HEIGHT: shape[1],
        CONF_INPUT_ORDER: "GRAY" if shape[3] == 1 else "RGB",
        CONF_FRAME_WIDTH: 0,
        CONF_FRAME_HEIGHT: 0,
        CONF_INVERT: False,
    }
    # These describe the fixed input tensor, so a different value cannot work.
    fixed = (
        CONF_INPUT_TYPE,
        CONF_INPUT_CHANNELS,
        CONF_INPUT_WIDTH,
        CONF_INPUT_HEIGHT,
    )
    for key, default in values.items():
        if (value := entry.get(key)) is None:
            continue
        if key in fixed and value != default:
            raise cv.Invalid(
                f"{key} is {value}, but the model's input tensor has {default}; "
                f"use frame_width and frame_height for a frame of another size"
            )
        values[key] = value
    if bool(values[CONF_FRAME_WIDTH]) != bool(values[CONF_FRAME_HEIGHT]):
        raise cv.Invalid(
            "frame_width and frame_height must be set together; the pipeline scales "
            "the whole frame"
        )
    if (values[CONF_INPUT_ORDER] == "GRAY") != (values[CONF_INPUT_CHANNELS] == 1):
        raise cv.Invalid(
            "input_order: GRAY goes with input_channels: 1, and RGB or BGR with 3; "
            "a three-channel model has a colour order to apply"
        )
    values[CONF_MEAN], values[CONF_STD] = _normalization(entry, tensor)
    return values


def final_validate_image(config: ConfigType) -> Path:
    """Check the entry and the model's image input while validating; return the model path."""
    final_validate(config)
    model_path, _ = resolve_model_source(config)
    resolve_image_config(config, model_path)
    _warn_unknown_range(config, model_path)
    return model_path


def _warn_unknown_range(config: ConfigType, model_path: Path) -> None:
    """Warn when raw pixels are passed to an input that does not look made for them."""
    if any(key in config for key in (CONF_NORMALIZE, CONF_MEAN, CONF_STD)):
        return
    tensor = read_model_io(model_path).inputs[0]
    limits = _quantized_range(tensor)
    # Raw pixels need an input that reaches at least 127, as a scale of 1 gives.
    if (
        limits is None
        or limits[1] >= 16.0
        or _model_normalization(tensor) != RAW_PIXELS
    ):
        return
    _LOGGER.warning(
        "Model '%s' takes input values from %.2f to %.2f, which raw pixels exceed; "
        "set %s and %s to the ones it was trained with",
        Path(str(model_path)).name,
        *limits,
        CONF_MEAN,
        CONF_STD,
    )


def final_validate_classifier(config: ConfigType) -> None:
    """Check an image classifier entry while validating; tflite_camera reuses it."""
    model_path = final_validate_image(config)
    # The classification decoder reads float32, uint8 and int8 scores.
    output = read_model_io(model_path).outputs[0]
    name = Path(str(model_path)).name
    if output.type not in CLASSIFIER_TYPES:
        raise cv.Invalid(
            f"Model '{name}' declares the output type '{output.type}'; "
            f"a classifier needs float32, uint8 or int8 scores"
        )
    # The decoder needs at least one score, so a scalar or zero-sized output has none.
    if not output.shape or any(dim <= 0 for dim in output.shape):
        raise cv.Invalid(
            f"Model '{name}' declares the output shape {list(output.shape)}; "
            f"a classifier needs a non-empty score tensor"
        )


FINAL_VALIDATE_SCHEMA = final_validate_classifier


def build_pipeline(config: ConfigType, model_path: Path) -> cg.MockObj:
    """Create the frame pipeline a kind that consumes images reuses."""
    values = resolve_image_config(config, model_path)
    pipeline = cg.new_Pvariable(config[CONF_PIPELINE_ID])
    cg.add(
        pipeline.set_geometry(
            values[CONF_INPUT_WIDTH],
            values[CONF_INPUT_HEIGHT],
            values[CONF_INPUT_CHANNELS],
        )
    )
    cg.add(pipeline.set_channel_order(CHANNEL_ORDERS[values[CONF_INPUT_ORDER]]))
    if values[CONF_FRAME_WIDTH]:
        cg.add(
            pipeline.set_frame_geometry(
                values[CONF_FRAME_WIDTH], values[CONF_FRAME_HEIGHT]
            )
        )
    if values[CONF_INPUT_TYPE] == "float32":
        cg.add_define("USE_TFLITE_IMAGE_FLOAT32")
    cg.add(pipeline.set_normalization(values[CONF_MEAN], values[CONF_STD]))
    cg.add(pipeline.set_invert(values[CONF_INVERT]))
    return pipeline


async def configure(var: cg.MockObj, config: ConfigType, model_path: Path) -> None:
    """Create the image pipeline and the classification decoder for one model."""
    cg.add(var.set_input_pipeline(build_pipeline(config, model_path)))
    # The runtime processes the output itself in run_inference(), so it needs the
    # same settings as the decoder.
    cg.add(var.set_output_processing(config[CONF_OUTPUT_PROCESSING]))
    cg.add(var.set_scale_factor(config[CONF_SCALE_FACTOR]))
    decoder = cg.new_Pvariable(
        config[CONF_DECODER_ID],
        config[CONF_OUTPUT_PROCESSING],
        config[CONF_SCALE_FACTOR],
        config.get(CONF_DEBUG, False),
    )
    cg.add(var.set_output_decoder(decoder))


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then the pipeline and decoder."""
    var, model_path = await declare_model(config)
    await configure(var, config, model_path)
