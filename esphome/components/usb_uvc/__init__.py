"""USB webcams (USB Video Class, MJPEG) as a camera entity."""

import esphome.codegen as cg
from esphome.components import esp32, usb_host
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
    CONF_PID,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_RESOLUTION
from esphome.core.entity_helpers import setup_entity
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
# Frame buffers hold whole JPEG frames, so they go to PSRAM
DEPENDENCIES = ["esp32", "psram"]
# usb_host installs the USB host library, services its events and limits the variants
AUTO_LOAD = ["camera", "usb_host"]
DOMAIN = "usb_uvc"

# Keep in sync with esphome/idf_component.yml
USB_HOST_UVC_VERSION = "2.6.1"
# The configuration descriptor of a webcam is about 1 to 3 KB; a device whose descriptor does not fit is not
# enumerated at all
CONTROL_TRANSFER_SIZE = 4096

usb_uvc_ns = cg.esphome_ns.namespace("usb_uvc")
UVCCamera = usb_uvc_ns.class_("UVCCamera", cg.Component, cg.EntityBase)


def _whole_framerate(value: float) -> float:
    """A UVC frame interval is set as a whole number of frames per second here."""
    if value != int(value):
        raise cv.Invalid("framerate must be a whole number of fps")
    return value


def _request_control_transfer_size(config: ConfigType) -> ConfigType:
    usb_host.request_control_transfer_size(CONTROL_TRANSFER_SIZE)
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
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _request_control_transfer_size,
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    esp32.add_idf_component(name="espressif/usb_host_uvc", ref=USB_HOST_UVC_VERSION)
    width, height = config[CONF_RESOLUTION]
    idle_framerate = config[CONF_IDLE_FRAMERATE]
    var = cg.new_Pvariable(
        config[CONF_ID],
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
    await cg.register_component(var, config)
