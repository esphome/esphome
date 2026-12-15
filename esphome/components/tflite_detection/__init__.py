"""Object detection pipeline for tflite_micro_runtime.

The model's four output tensors are boxes, classes, scores and the detection count.
The frame preprocessing is the image pipeline from tflite_image; this kind adds the
detection keys and the decoder.
"""

import math
from pathlib import Path

import esphome.codegen as cg
from esphome.components.tflite_image import (
    FRAME_SCHEMA,
    build_pipeline,
    final_validate_image,
)
from esphome.components.tflite_micro_runtime import PER_MODEL_SCHEMA, declare_model
from esphome.components.tflite_model_io.model_reader import read_model_io
from esphome.components.tflite_output_processor import CONF_DECODER_ID
import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_detection"

# The library components are loaded for the model; only this one appears in the YAML.
AUTO_LOAD = ["tflite_image", "tflite_micro_runtime"]
MULTI_CONF = True

CONF_SCORE_THRESHOLD = "score_threshold"
CONF_MAX_DETECTIONS = "max_detections"
CONF_IOU_THRESHOLD = "iou_threshold"

# The tensor types read_tensor_value() can decode.
READABLE_TYPES = ("float32", "uint8", "int8", "int32")


tflite_detection_ns = cg.esphome_ns.namespace("tflite_detection")
DetectionDecoder = tflite_detection_ns.class_("DetectionDecoder")
Detection = tflite_detection_ns.struct("Detection")

DETECTION_SCHEMA = FRAME_SCHEMA.extend(
    {
        cv.Optional(CONF_SCORE_THRESHOLD, default=0.5): cv.percentage,
        cv.Optional(CONF_MAX_DETECTIONS, default=10): cv.int_range(min=1, max=64),
        cv.Optional(CONF_IOU_THRESHOLD, default=0.5): cv.percentage,
        cv.GenerateID(CONF_DECODER_ID): cv.declare_id(DetectionDecoder),
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(DETECTION_SCHEMA).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def validate_model_io(model_path: Path) -> None:
    """Reject a model whose outputs the detection decoder cannot read."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    if len(model_io.outputs) != 4:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.outputs)} output tensors; a "
            f"detection model needs boxes, classes, scores and the detection count"
        )
    for index, output in enumerate(model_io.outputs):
        if output.type not in READABLE_TYPES:
            raise cv.Invalid(
                f"Model '{name}' declares the output type '{output.type}' for "
                f"output {index}; the decoder reads float32, uint8, int8 or int32"
            )
    boxes = model_io.outputs[0].shape
    if len(boxes) != 3 or boxes[0] != 1 or boxes[1] <= 0 or boxes[2] != 4:
        raise cv.Invalid(
            f"Model '{name}' declares the boxes tensor {list(boxes)}; the decoder "
            f"needs [1, N, 4] with N above zero"
        )
    # The decoder reads the classes and the scores by box index, in this order.
    for index, label in ((1, "classes"), (2, "scores")):
        shape = model_io.outputs[index].shape
        if tuple(shape) != (1, boxes[1]):
            raise cv.Invalid(
                f"Model '{name}' declares the {label} tensor {list(shape)} as "
                f"output {index}; the decoder needs [1, {boxes[1]}], one value "
                f"per box, with the boxes, classes, scores and count in this order"
            )
    detection_count = model_io.outputs[3].shape
    if not detection_count or any(dim <= 0 for dim in detection_count):
        raise cv.Invalid(
            f"Model '{name}' declares the detection count tensor "
            f"{list(detection_count)}; the decoder needs at least one value"
        )
    if math.prod(detection_count) != 1:
        raise cv.Invalid(
            f"Model '{name}' declares the detection count tensor "
            f"{list(detection_count)}; the decoder needs a single value"
        )


def _final_validate(config: ConfigType) -> None:
    """Check the model while validating, so a bad one is a config error."""
    validate_model_io(final_validate_image(config))


FINAL_VALIDATE_SCHEMA = _final_validate


async def configure(var: cg.MockObj, config: ConfigType, model_path: Path) -> None:
    """Create the frame pipeline and the detection decoder for one model."""
    validate_model_io(model_path)
    cg.add(var.set_input_pipeline(build_pipeline(config, model_path)))
    # Sized now, so decoding never allocates.
    detections = cg.static_buffer(
        config[CONF_DECODER_ID], Detection, config[CONF_MAX_DETECTIONS]
    )
    decoder = cg.new_Pvariable(
        config[CONF_DECODER_ID],
        config[CONF_SCORE_THRESHOLD],
        detections,
        config[CONF_MAX_DETECTIONS],
        config[CONF_IOU_THRESHOLD],
    )
    cg.add(var.set_output_decoder(decoder))


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then the pipeline and decoder."""
    var, model_path = await declare_model(config)
    await configure(var, config, model_path)
