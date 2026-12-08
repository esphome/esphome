"""Run a TFLite model on frames from an esp32_camera.

The camera delivers JPEG frames; the camera_decoder component decodes them to
RGB888 and the image pipeline from tflite_image scales and fills the model's
input tensor. The model, the options and the classification decoder are the
same as an image entry of tflite_image. Decoding and inference run on a task of
their own, so the main loop never waits for a frame.
"""

from dataclasses import dataclass, field
import logging

import esphome.codegen as cg
from esphome.components import camera_decoder, esp32_camera, psram
from esphome.components.camera_decoder import ESP32CameraJPEGDecoder
from esphome.components.tflite_image import (
    CONF_FRAME_HEIGHT,
    CONF_FRAME_WIDTH,
    IMAGE_SCHEMA,
    configure as configure_image,
    final_validate_classifier,
)
from esphome.components.tflite_micro_runtime import PER_MODEL_SCHEMA, declare_model
import esphome.config_validation as cv
from esphome.const import (
    CONF_HEIGHT,
    CONF_ID,
    CONF_RESOLUTION,
    CONF_ROTATION,
    CONF_WIDTH,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_camera"

AUTO_LOAD = [
    "camera",
    "camera_decoder",
    "tflite_image",
    "tflite_micro_runtime",
    "tflite_output_processor",
]
DEPENDENCIES = ["esp32"]
MULTI_CONF = True

CONF_CAMERA_ID = "camera_id"
CONF_MIN_INTERVAL = "min_interval"
CONF_LISTENER_ID = "listener_id"
CONF_JPEG_DECODER_ID = "jpeg_decoder_id"

camera_ns = cg.esphome_ns.namespace("camera")
CameraListener = camera_ns.class_("CameraListener")

tflite_camera_ns = cg.esphome_ns.namespace("tflite_camera")
TFLiteCamera = tflite_camera_ns.class_("TFLiteCamera", cg.Component, CameraListener)

# The decoded frame carries its own size, so the pipeline takes the frame
# geometry from the decoded spec at run time. A configured frame size would be
# a second, possibly wrong, source of truth for the same value.
CAMERA_IMAGE_SCHEMA = cv.Schema(
    {
        key: value
        for key, value in IMAGE_SCHEMA.schema.items()
        if key not in (CONF_FRAME_WIDTH, CONF_FRAME_HEIGHT)
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(CAMERA_IMAGE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(
        {
            cv.Required(CONF_CAMERA_ID): cv.use_id(esp32_camera.ESP32Camera),
            cv.Optional(CONF_ROTATION, default=0): cv.one_of(0, 90, 180, 270),
            # Frames that arrive while the task still works on the previous one are
            # dropped anyway; this only spaces out the inferences further.
            cv.Optional(
                CONF_MIN_INTERVAL, default="0ms"
            ): cv.positive_time_period_milliseconds,
            cv.GenerateID(CONF_LISTENER_ID): cv.declare_id(TFLiteCamera),
            cv.GenerateID(CONF_JPEG_DECODER_ID): cv.declare_id(ESP32CameraJPEGDecoder),
        }
    ),
    cv.only_on_esp32,
)


@dataclass
class _CameraFrames:
    """The frame size of each entry's camera, recorded by final validation."""

    sizes: dict[str, tuple[int, int]] = field(default_factory=dict)


def _frames() -> _CameraFrames:
    return CORE.data.setdefault(DOMAIN, _CameraFrames())


def _frame_size(resolution: str) -> tuple[int, int]:
    """Width and height of an esp32_camera resolution, also for a name like VGA."""
    frame_size = str(esp32_camera.FRAME_SIZES[resolution.upper()])
    for name, value in esp32_camera.FRAME_SIZES.items():
        if str(value) == frame_size and "X" in name:
            width, height = name.split("X")
            return int(width), int(height)
    raise cv.Invalid(f"Unknown camera resolution {resolution}")


def _final_validate(config: ConfigType) -> None:
    """Validate the model and that the selected camera delivers JPEG frames."""
    final_validate_classifier(config)
    camera_config = fv.get_declaring_config(config[CONF_CAMERA_ID])
    if (
        camera_config[esp32_camera.CONF_PIXEL_FORMAT] != "JPEG"
        and camera_config.get(esp32_camera.CONF_JPEG_QUALITY, 0) == 0
    ):
        raise cv.Invalid(
            "tflite_camera requires JPEG frames; set pixel_format: JPEG or enable "
            "JPEG conversion with a nonzero jpeg_quality on the selected esp32_camera"
        )
    width, height = _frame_size(str(camera_config[CONF_RESOLUTION]))
    _frames().sizes[str(config[CONF_ID])] = (width, height)
    if not psram.is_enabled():
        _LOGGER.warning(
            "tflite_camera decodes %dx%d frames to RGB888 (%d bytes) without a psram: "
            "component; unless the frame is small, the decoder buffer does not fit the "
            "internal RAM",
            width,
            height,
            width * height * 3,
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    """Create the runtime, the image pipeline, the decoder and the camera listener."""
    var, model_path = await declare_model(config)
    await configure_image(var, config, model_path)

    # camera_decoder's own code generation, so its define, library and buffer
    # sizing stay in one place. The camera's resolution sizes the buffer at boot.
    width, height = _frames().sizes[str(config[CONF_ID])]
    await camera_decoder.to_code(
        {
            CONF_ID: config[CONF_JPEG_DECODER_ID],
            camera_decoder.CONF_OUTPUT_TYPE: cv.enum(
                camera_decoder.OUTPUT_TYPES, upper=True
            )("RGB888"),
            CONF_ROTATION: config[CONF_ROTATION],
            CONF_WIDTH: width,
            CONF_HEIGHT: height,
        }
    )
    decoder = await cg.get_variable(config[CONF_JPEG_DECODER_ID])
    listener = cg.new_Pvariable(config[CONF_LISTENER_ID], var)
    cg.add(listener.set_decoder(decoder))
    camera_var = await cg.get_variable(config[CONF_CAMERA_ID])
    cg.add(listener.set_camera(camera_var))
    cg.add(listener.set_min_interval(config[CONF_MIN_INTERVAL]))
    await cg.register_component(listener, config)
