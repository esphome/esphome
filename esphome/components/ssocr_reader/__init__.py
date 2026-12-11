"""Reads seven-segment displays out of esp32_camera frames."""

import logging

import esphome.codegen as cg
from esphome.components import camera, camera_decoder, esp32_camera
from esphome.components.const import CONF_WINDOW
import esphome.config_validation as cv
from esphome.const import (
    CONF_HEIGHT,
    CONF_ID,
    CONF_RESOLUTION,
    CONF_ROTATION,
    CONF_WIDTH,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["seven_segment_ocr", "sensor"]
CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["esp32_camera", "camera_decoder"]
DOMAIN = "ssocr_reader"

CONF_CAMERA_ID = "camera_id"
CONF_DECODER_ID = "decoder_id"
CONF_CROP_X = "crop_x"
CONF_CROP_Y = "crop_y"
CONF_CROP_W = "crop_w"
CONF_CROP_H = "crop_h"
CONF_THRESHOLD_LEVEL = "threshold_level"
CONF_DIGIT_COUNT = "digit_count"

_LOGGER = logging.getLogger(__name__)

# An OV2640 window is rounded down to whole JPEG blocks of this size.
OV2640_BLOCK_WIDTH = 16
OV2640_BLOCK_HEIGHT = 8

# Without PSRAM the crop buffer is static internal RAM, so a larger one is worth a warning.
LARGE_CROP_WITHOUT_PSRAM = 32 * 1024

ssocr_reader_ns = cg.esphome_ns.namespace("ssocr_reader")
SSOCRReader = ssocr_reader_ns.class_("SSOCRReader", cg.PollingComponent)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SSOCRReader),
        cv.Required(CONF_CAMERA_ID): cv.use_id(esp32_camera.ESP32Camera),
        cv.Required(CONF_DECODER_ID): cv.use_id(camera.Decoder),
        cv.Optional(CONF_CROP_X, default=0): cv.int_range(min=0),
        cv.Optional(CONF_CROP_Y, default=0): cv.int_range(min=0),
        cv.Required(CONF_CROP_W): cv.positive_not_null_int,
        cv.Required(CONF_CROP_H): cv.positive_not_null_int,
        cv.Optional(CONF_THRESHOLD_LEVEL, default=128): cv.int_range(min=0, max=255),
        cv.Optional(CONF_DIGIT_COUNT, default=6): cv.int_range(min=1, max=7),
    }
).extend(cv.polling_component_schema("60s"))

# Frame size resolved in final_validate and read back by to_code, so codegen
# never has to guess it from substitutions.
_KEY_CAMERA_FRAME = "_ssocr_camera_frame"
_KEY_DECODER_RGB888 = "_ssocr_decoder_rgb888"


def _enum_name(value: object) -> str:
    """Return the C++ enumerator name behind a validated ``cv.enum`` value."""
    return str(getattr(value, "enum_value", value)).rsplit("::", 1)[-1]


def _resolution_dimensions(resolution: object) -> tuple[int, int]:
    """Map an esp32_camera resolution to its pixel dimensions."""
    name = _enum_name(resolution).upper().removeprefix("ESP32_CAMERA_SIZE_")
    parts = name.split("X")
    if len(parts) == 2 and parts[0].isdigit() and parts[1].isdigit():
        return int(parts[0]), int(parts[1])
    raise cv.Invalid(f"Unknown camera resolution {resolution}")


def _ov2640_window_dimensions(
    window: ConfigType, width: int, height: int
) -> tuple[int, int]:
    """Return the size an OV2640 publishes for a window inside a frame of this size."""
    window_width = min(window[CONF_WIDTH], width)
    window_height = min(window[CONF_HEIGHT], height)
    return (
        max(window_width - window_width % OV2640_BLOCK_WIDTH, OV2640_BLOCK_WIDTH),
        max(window_height - window_height % OV2640_BLOCK_HEIGHT, OV2640_BLOCK_HEIGHT),
    )


def _final_validate(config: ConfigType) -> ConfigType:
    """Resolve the decoded frame size and check it against the crop and the decoder."""
    camera_config = fv.get_declaring_config(config[CONF_CAMERA_ID])
    width, height = _resolution_dimensions(camera_config[CONF_RESOLUTION])

    pixel_format = camera_config[esp32_camera.CONF_PIXEL_FORMAT]
    # A non-zero jpeg_quality makes esp32_camera convert the frame to JPEG, so
    # the listener receives JPEG even when pixel_format is not JPEG.
    jpeg_quality = camera_config[esp32_camera.CONF_JPEG_QUALITY]
    delivered = "JPEG" if pixel_format == "JPEG" or jpeg_quality != 0 else pixel_format
    if delivered != "JPEG":
        raise cv.Invalid(
            f"ssocr_reader needs JPEG frames, but the referenced camera "
            f"delivers {delivered}. Set pixel_format: JPEG, or set a jpeg_quality "
            f"so the camera converts the frame to JPEG.",
            path=[CONF_CAMERA_ID],
        )

    decoder_config = fv.get_declaring_config(config[CONF_DECODER_ID])
    output_format = _enum_name(decoder_config[camera_decoder.CONF_OUTPUT_TYPE])
    if output_format not in ("PIXEL_FORMAT_GRAYSCALE", "PIXEL_FORMAT_RGB888"):
        raise cv.Invalid(
            "ssocr_reader needs the decoder's GRAYSCALE or RGB888 output. Set "
            "output_type on the referenced camera_decoder.",
            path=[CONF_DECODER_ID],
        )

    # Only the OV2640 publishes a window at its own size, and only with JPEG output.
    window_size = None
    if pixel_format == "JPEG" and (window := camera_config.get(CONF_WINDOW)):
        window_size = _ov2640_window_dimensions(window, width, height)

    # A quarter turn swaps the decoded frame dimensions that the crop is measured against.
    if decoder_config[CONF_ROTATION] in (90, 270):
        width, height = height, width
        if window_size:
            window_size = window_size[::-1]

    if (
        config[CONF_CROP_X] + config[CONF_CROP_W] > width
        or config[CONF_CROP_Y] + config[CONF_CROP_H] > height
    ):
        raise cv.Invalid(
            f"Crop ({config[CONF_CROP_X]},{config[CONF_CROP_Y]} "
            f"{config[CONF_CROP_W]}x{config[CONF_CROP_H]}) does not fit in the "
            f"decoded {width}x{height} frame",
            path=[CONF_CROP_W],
        )

    # The sensor model is unknown here and the others scale a window back to the
    # resolution, so a crop that only misses the window is not an error.
    if window_size and (
        config[CONF_CROP_X] + config[CONF_CROP_W] > window_size[0]
        or config[CONF_CROP_Y] + config[CONF_CROP_H] > window_size[1]
    ):
        _LOGGER.warning(
            "The ssocr_reader crop does not fit in the %dx%d camera window. An OV2640 "
            "publishes frames of that size, so measure the crop inside the window",
            *window_size,
        )

    crop_size = config[CONF_CROP_W] * config[CONF_CROP_H]
    psram = fv.full_config.get().get("psram", {"disabled": True})
    if psram.get("disabled") and crop_size > LARGE_CROP_WITHOUT_PSRAM:
        _LOGGER.warning(
            "The %d byte crop buffer of ssocr_reader uses internal RAM. Add psram: "
            "or reduce the crop if the build runs out of memory",
            crop_size,
        )

    config[_KEY_CAMERA_FRAME] = (width, height)
    config[_KEY_DECODER_RGB888] = output_format == "PIXEL_FORMAT_RGB888"
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    cam = await cg.get_variable(config[CONF_CAMERA_ID])
    decoder = await cg.get_variable(config[CONF_DECODER_ID])
    frame_width, frame_height = config[_KEY_CAMERA_FRAME]
    crop = cg.static_buffer(
        config[CONF_ID], cg.uint8, config[CONF_CROP_W] * config[CONF_CROP_H], psram=True
    )
    var = cg.new_Pvariable(
        config[CONF_ID],
        cam,
        decoder,
        frame_width,
        frame_height,
        crop,
        config[CONF_CROP_X],
        config[CONF_CROP_Y],
        config[CONF_CROP_W],
        config[CONF_CROP_H],
    )
    await cg.register_component(var, config)
    cg.add_define("USE_SSOCR_READER")
    if config[_KEY_DECODER_RGB888]:
        cg.add_define("USE_SSOCR_READER_RGB888")

    cg.add(var.set_threshold_level(config[CONF_THRESHOLD_LEVEL]))
    cg.add(var.set_digit_count(config[CONF_DIGIT_COUNT]))
