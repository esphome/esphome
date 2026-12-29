from typing import Any

import esphome.codegen as cg
import esphome.config_validation as cv

CODEOWNERS = ["@DT-art1", "@bdraco"]
DOMAIN = "camera"


camera_ns = cg.esphome_ns.namespace("camera")

PixelFormat = camera_ns.enum("PixelFormat")

Decoder = camera_ns.class_("Decoder")

_request_image_listener_slot = cg.slot_counter("ESPHOME_CAMERA_IMAGE_CALLBACK_COUNT")


def request_image_listener() -> None:
    """Reserve a slot for one Camera::add_image_callback() subscriber."""
    _request_image_listener_slot()


def whole_framerate(value: Any) -> int:
    """Validate a frame rate that must be a whole number, from 1 to 60 fps."""
    framerate = cv.All(cv.framerate, cv.Range(min=1, max=60))(value)
    if framerate != int(framerate):
        raise cv.Invalid("framerate must be a whole number of fps")
    return int(framerate)


def idle_framerate(value: Any) -> float:
    """Validate how often to take a picture while nobody asks for one: at most 1 fps, 0 for never."""
    return cv.All(cv.framerate, cv.Range(min=0, max=1))(value)


def idle_update_interval(framerate: float) -> int:
    """The interval in ms for a value of idle_framerate(), or 0 to take no pictures while idle."""
    return int(1000 / framerate) if framerate else 0
