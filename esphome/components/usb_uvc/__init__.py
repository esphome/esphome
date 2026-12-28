"""USB webcams (USB Video Class, MJPEG) as a camera entity."""

import esphome.codegen as cg
from esphome.components import camera_encoder, esp32, psram, usb_host
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
    CONF_PID,
)
import esphome.config_validation as cv
from esphome.const import CONF_INFRARED, CONF_RESOLUTION
from esphome.core.entity_helpers import setup_entity
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
# Frame buffers hold whole JPEG frames, so they go to PSRAM
DEPENDENCIES = ["esp32", "psram"]
# usb_host installs the USB host library, services its events and limits the variants
AUTO_LOAD = ["camera", "usb_host"]
DOMAIN = "usb_uvc"

CONF_ENCODER_ID = "encoder_id"
CONF_USB_UVC_ID = "usb_uvc_id"

# Keep in sync with esphome/idf_component.yml
USB_HOST_UVC_VERSION = "2.6.1"
# The configuration descriptor of a webcam is about 1 to 3 KB; a device whose descriptor does not fit is not
# enumerated at all
CONTROL_TRANSFER_SIZE = 4096
# The largest packet the driver takes from a camera at full speed (MAX_MPS_IN). It fits every port, and leaves room for
# the 1024 bytes of a high-speed packet on the high-speed port of the ESP32-P4.
MAX_PACKET_SIZE = 596

usb_uvc_ns = cg.esphome_ns.namespace("usb_uvc")
UVCCamera = usb_uvc_ns.class_("UVCCamera", cg.Component, cg.EntityBase)


def _whole_framerate(value: float) -> float:
    """A UVC frame interval is set as a whole number of frames per second here."""
    if value != int(value):
        raise cv.Invalid("framerate must be a whole number of fps")
    return value


def _request_usb_resources(config: ConfigType) -> ConfigType:
    usb_host.request_control_transfer_size(CONTROL_TRANSFER_SIZE)
    usb_host.request_periodic_fifo(in_bytes=MAX_PACKET_SIZE)
    return config


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(UVCCamera),
            # 0 takes the first camera that is plugged in
            cv.Optional(usb_host.CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_RESOLUTION, default="640x480"): cv.dimensions,
            cv.Optional(CONF_FRAMERATE, default="15 fps"): cv.All(
                cv.framerate, cv.Range(min=1, max=60), _whole_framerate
            ),
            cv.Optional(CONF_IDLE_FRAMERATE, default="0.1 fps"): cv.All(
                cv.framerate, cv.Range(min=0, max=1)
            ),
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=3): cv.int_range(min=2, max=4),
            # The second camera of a webcam for face recognition. It sends plain grayscale frames, so they are
            # encoded here.
            cv.Optional(CONF_INFRARED): cv.Schema(
                {
                    cv.GenerateID(CONF_ENCODER_ID): cv.use_id(camera_encoder.Encoder),
                    cv.Optional(CONF_RESOLUTION, default="640x360"): cv.dimensions,
                }
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _request_usb_resources,
)


def _final_validate(config: ConfigType) -> None:
    if not psram.is_enabled():
        raise cv.Invalid(
            "usb_uvc needs PSRAM for its frame buffers, but psram is disabled"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def get_controls_hub(config: ConfigType) -> cg.MockObj:
    """The camera of a platform with picture controls."""
    cg.add_define("USE_USB_UVC_CONTROLS")
    return await cg.get_variable(config[CONF_USB_UVC_ID])


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    esp32.add_idf_component(name="espressif/usb_host_uvc", ref=USB_HOST_UVC_VERSION)
    width, height = config[CONF_RESOLUTION]
    idle_framerate = config[CONF_IDLE_FRAMERATE]
    var = await cg.new_component(
        config,
        config[usb_host.CONF_VID],
        config[CONF_PID],
        width,
        height,
        int(config[CONF_FRAMERATE]),
        config[CONF_FRAME_BUFFER_COUNT],
        # 0 turns the idle requests off
        int(1000 / idle_framerate) if idle_framerate else 0,
    )
    await setup_entity(var, config, "camera")
    if (infrared := config.get(CONF_INFRARED)) is not None:
        cg.add_define("USE_USB_UVC_INFRARED")
        encoder = await cg.get_variable(infrared[CONF_ENCODER_ID])
        cg.add(var.set_infrared_camera(encoder, *infrared[CONF_RESOLUTION]))
