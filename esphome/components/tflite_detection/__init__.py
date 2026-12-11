"""Object detection pipeline for tflite_micro_runtime.

An SSD model's four output tensors are boxes, classes, scores and the detection count;
a YOLO model has one tensor of raw candidates, selected with ``output_format``. The
frame preprocessing is the image pipeline from tflite_image; this kind adds the
detection keys and the decoder.
"""

import logging
from pathlib import Path

import esphome.codegen as cg
from esphome.components.tflite_image import (
    FRAME_SCHEMA,
    build_pipeline,
    final_validate_image,
)
from esphome.components.tflite_micro_runtime import PER_MODEL_SCHEMA, declare_model
from esphome.components.tflite_model_io.model_reader import ModelIo, read_model_io
from esphome.components.tflite_output_processor import CONF_DECODER_ID
import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_detection"
_LOGGER = logging.getLogger(__name__)

# The library components are loaded for the model; only this one appears in the YAML.
AUTO_LOAD = ["tflite_image", "tflite_micro_runtime"]
MULTI_CONF = True

CONF_SCORE_THRESHOLD = "score_threshold"
CONF_MAX_DETECTIONS = "max_detections"
CONF_IOU_THRESHOLD = "iou_threshold"
CONF_OUTPUT_FORMAT = "output_format"

# YOLO candidates kept for suppression, per detection the decoder reports.
YOLO_POOL_FACTOR = 4


tflite_detection_ns = cg.esphome_ns.namespace("tflite_detection")
DetectionDecoder = tflite_detection_ns.class_("DetectionDecoder")
Detection = tflite_detection_ns.struct("Detection")
DetectionFormat = tflite_detection_ns.enum("DetectionFormat", is_class=True)
OUTPUT_FORMATS = {
    "ssd": DetectionFormat.DETECTION_FORMAT_SSD,
    "yolov5": DetectionFormat.DETECTION_FORMAT_YOLOV5,
    "yolov8": DetectionFormat.DETECTION_FORMAT_YOLOV8,
}

DETECTION_SCHEMA = FRAME_SCHEMA.extend(
    {
        cv.Optional(CONF_SCORE_THRESHOLD, default=0.5): cv.percentage,
        cv.Optional(CONF_MAX_DETECTIONS, default=10): cv.int_range(min=1, max=64),
        cv.Optional(CONF_IOU_THRESHOLD, default=0.5): cv.percentage,
        cv.Optional(CONF_OUTPUT_FORMAT, default="ssd"): cv.enum(
            OUTPUT_FORMATS, lower=True
        ),
        cv.GenerateID(CONF_DECODER_ID): cv.declare_id(DetectionDecoder),
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(DETECTION_SCHEMA).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def _validate_yolo_output(name: str, model_io: ModelIo, output_format: str) -> None:
    """Reject a model whose single output is not the YOLO candidate matrix."""
    if len(model_io.outputs) != 1:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.outputs)} output tensors; a "
            f"{output_format} model has one"
        )
    output = model_io.outputs[0]
    shape = list(output.shape)
    # yolov5: [1, candidates, 5 + classes]; yolov8: [1, 4 + classes, candidates].
    values_axis, minimum, layout = (
        (2, 6, "[1, candidates, 5 + classes]")
        if output_format == "yolov5"
        else (1, 5, "[1, 4 + classes, candidates]")
    )
    if (
        output.type not in ("float32", "int8", "uint8")
        or len(shape) != 3
        or shape[0] != 1
        or min(shape) <= 0
        or shape[values_axis] < minimum
    ):
        raise cv.Invalid(
            f"Model '{name}' declares the output {output.type} {shape}; "
            f"{output_format} needs {layout}"
        )
    # Both layouts are [1, a, b], but a real export has far more candidates than values.
    if shape[values_axis] > shape[3 - values_axis]:
        other = "yolov8" if output_format == "yolov5" else "yolov5"
        _LOGGER.warning(
            "Model '%s' has the output %s, which gives fewer candidates than values "
            "per candidate as %s. Check whether %s should be %s",
            name,
            shape,
            output_format,
            CONF_OUTPUT_FORMAT,
            other,
        )


def validate_model_io(model_path: Path, output_format: str = "ssd") -> None:
    """Reject a model whose outputs the detection decoder cannot read."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    if output_format != "ssd":
        _validate_yolo_output(name, model_io, output_format)
        return
    if len(model_io.outputs) != 4:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.outputs)} output tensors; a "
            f"detection model needs boxes, classes, scores and the detection count"
        )
    boxes = model_io.outputs[0].shape
    if len(boxes) != 3 or boxes[2] != 4:
        raise cv.Invalid(
            f"Model '{name}' declares the boxes tensor {list(boxes)}; the decoder "
            f"needs [1, N, 4]"
        )


def _final_validate(config: ConfigType) -> None:
    """Check the model while validating, so a bad one is a config error."""
    validate_model_io(final_validate_image(config), config[CONF_OUTPUT_FORMAT])


FINAL_VALIDATE_SCHEMA = _final_validate


async def configure(var: cg.MockObj, config: ConfigType, model_path: Path) -> None:
    """Create the frame pipeline and the detection decoder for one model."""
    validate_model_io(model_path, config[CONF_OUTPUT_FORMAT])
    cg.add(var.set_input_pipeline(build_pipeline(config, model_path)))
    max_detections = config[CONF_MAX_DETECTIONS]
    # A YOLO decoder scores every candidate once into a pool of the best ones,
    # then suppresses within the pool; SSD needs none.
    pool = (
        0 if config[CONF_OUTPUT_FORMAT] == "ssd" else max_detections * YOLO_POOL_FACTOR
    )
    # Sized now, so decoding never allocates: the kept boxes, then the pool.
    detections = cg.static_buffer(
        config[CONF_DECODER_ID], Detection, max_detections + pool
    )
    decoder = cg.new_Pvariable(
        config[CONF_DECODER_ID],
        config[CONF_SCORE_THRESHOLD],
        detections,
        max_detections,
        config[CONF_IOU_THRESHOLD],
        config[CONF_OUTPUT_FORMAT],
        cg.RawExpression(f"{detections} + {max_detections}") if pool else cg.nullptr,
        pool,
    )
    cg.add(var.set_output_decoder(decoder))


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then the pipeline and decoder."""
    var, model_path = await declare_model(config)
    await configure(var, config, model_path)
