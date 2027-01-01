"""USB webcams (USB Video Class, MJPEG) as a camera entity."""

from collections.abc import Callable
import math
from typing import Any

import esphome.codegen as cg
from esphome.components import camera, camera_encoder, esp32, network, psram, usb_host
from esphome.components.const import (
    CONF_FRAME_BUFFER_COUNT,
    CONF_FRAMERATE,
    CONF_IDLE_FRAMERATE,
    CONF_PID,
)
import esphome.config_validation as cv
from esphome.const import CONF_INFRARED, CONF_RESOLUTION, ENTITY_CATEGORY_CONFIG
from esphome.core.entity_helpers import setup_entity
from esphome.cpp_generator import MockObj, MockObjClass, SafeExpType
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts", "@youkorr"]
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
# The largest packet the driver takes from a camera on the S2 and S3 (MAX_MPS_IN). On the high-speed port of the
# ESP32-P4 the FIFO still leaves room for the 1024 bytes of a high-speed packet.
MAX_PACKET_SIZE = 596
# The resolution value that takes the first MJPEG frame size the camera lists
RESOLUTION_AUTO = "auto"

CONF_MAX_FRAMERATE = "max_framerate"

usb_uvc_ns = cg.esphome_ns.namespace("usb_uvc")
UVCCamera = usb_uvc_ns.class_("UVCCamera", cg.Component, cg.EntityBase)
Control = usb_uvc_ns.enum("Control")


def entities_schema(
    entity_schema: Callable[..., cv.Schema],
    entity_class: MockObjClass,
    controls: dict[str, dict[str, Any]],
    **kwargs: Any,
) -> cv.Schema:
    """The schema of a number, switch or select platform: an optional entity for each control in ``controls``."""
    return cv.Schema(
        {
            cv.GenerateID(CONF_USB_UVC_ID): cv.use_id(UVCCamera),
            **{
                cv.Optional(key): entity_schema(
                    entity_class,
                    entity_category=ENTITY_CATEGORY_CONFIG,
                    **options,
                    **kwargs,
                )
                for key, options in controls.items()
            },
        }
    )


def one_platform_per_camera(domain: str) -> Callable[[ConfigType], ConfigType]:
    """Refuse a second ``domain`` platform block for the same camera, whose entities would replace the first ones."""
    return fv.unique_platform_key(
        domain=domain,
        platform=DOMAIN,
        keys=(CONF_USB_UVC_ID,),
        message=f"Only one {DOMAIN} {domain} platform is allowed per camera, merge the blocks for '{{{CONF_USB_UVC_ID}}}'",
    )


def control(key: str) -> MockObj:
    """The Control enumerator of a configuration key."""
    return getattr(Control, f"CONTROL_{key.upper()}")


def apply_control(key: str, value: SafeExpType) -> str:
    """The ``apply=`` call that sets a control of the camera."""
    return str(MockObj("set_control")(control(key), value))


def _validate_resolution(value: list[int]) -> list[int]:
    """The camera stores each dimension in 16 bits."""
    if max(value) > 0xFFFF:
        raise cv.Invalid("width and height must be at most 65535")
    return value


def _validate_max_framerate(config: ConfigType) -> ConfigType:
    if (max_framerate := config.get(CONF_MAX_FRAMERATE)) is not None and (
        max_framerate > config[CONF_FRAMERATE]
    ):
        raise cv.Invalid(
            f"{CONF_MAX_FRAMERATE} must not be above {CONF_FRAMERATE}",
            path=[CONF_MAX_FRAMERATE],
        )
    return config


def _request_usb_resources(config: ConfigType) -> ConfigType:
    usb_host.request_control_transfer_size(CONTROL_TRANSFER_SIZE)
    usb_host.request_periodic_fifo(in_bytes=MAX_PACKET_SIZE)
    # Streams send whole frames; the default lwIP buffers cap them well below the frame rate
    network.require_high_performance_networking()
    return config


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(UVCCamera),
            # 0 takes the first camera that is plugged in
            cv.Optional(usb_host.CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_RESOLUTION, default="640x480"): cv.Any(
                # Dimensions first, so that a mistyped size gets their error and not the list of options
                cv.All(cv.dimensions, _validate_resolution),
                cv.one_of(RESOLUTION_AUTO, lower=True),
            ),
            cv.Optional(CONF_FRAMERATE, default="15 fps"): camera.whole_framerate,
            # Passes on fewer frames than the camera sends
            cv.Optional(CONF_MAX_FRAMERATE): cv.All(
                cv.framerate, cv.Range(min=1, max=60)
            ),
            cv.Optional(CONF_IDLE_FRAMERATE, default="0.1 fps"): camera.idle_framerate,
            cv.Optional(CONF_FRAME_BUFFER_COUNT, default=2): cv.int_range(min=2, max=4),
            # The second camera of a webcam for face recognition. It sends plain grayscale frames, so they are
            # encoded here.
            cv.Optional(CONF_INFRARED): cv.Schema(
                {
                    cv.GenerateID(CONF_ENCODER_ID): cv.use_id(camera_encoder.Encoder),
                    cv.Optional(CONF_RESOLUTION, default="640x360"): cv.All(
                        cv.dimensions, _validate_resolution
                    ),
                }
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_max_framerate,
    _request_usb_resources,
)


def _final_validate(config: ConfigType) -> None:
    if not psram.is_enabled():
        raise cv.Invalid(
            "usb_uvc needs PSRAM for its frame buffers, but psram is disabled"
        )
    # On the P4 the driver takes packets of up to 4096 bytes, sized for the high-speed port, and has no setting to
    # limit them; a full-speed webcam would get its 1023-byte packets, which do not fit the full-speed controller.
    if usb_host.uses_jtag_port():
        raise cv.Invalid(
            f"usb_uvc does not work on the full-speed port; remove "
            f"'{usb_host.CONF_JTAG_PORT}' from usb_host"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def get_controls_hub(config: ConfigType) -> cg.MockObj:
    """The camera of a platform with picture controls."""
    cg.add_define("USE_USB_UVC_CONTROLS")
    return await cg.get_variable(config[CONF_USB_UVC_ID])


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    esp32.add_idf_component(name="espressif/usb_host_uvc", ref=USB_HOST_UVC_VERSION)
    # Some webcams leave the end-of-header bit clear, and the driver would drop all of their packets
    esp32.set_idf_sdkconfig_default("CONFIG_UVC_CHECK_PAYLOAD_HEADER_EOH", False)
    # The worker task's stack is in PSRAM
    psram.request_external_task_stack()
    # 0x0 opens the stream at the first MJPEG frame size the camera lists
    resolution = config[CONF_RESOLUTION]
    width, height = (0, 0) if resolution == RESOLUTION_AUTO else resolution
    var = await cg.new_component(
        config,
        config[usb_host.CONF_VID],
        config[CONF_PID],
        width,
        height,
        config[CONF_FRAMERATE],
        config[CONF_FRAME_BUFFER_COUNT],
        camera.idle_update_interval(config[CONF_IDLE_FRAMERATE]),
    )
    await setup_entity(var, config, "camera")
    # A cap at the requested framerate holds nothing back, but the gate would still drop frames that come late
    if (max_framerate := config.get(CONF_MAX_FRAMERATE)) is not None and (
        max_framerate < config[CONF_FRAMERATE]
    ):
        cg.add(var.set_min_frame_interval_ms(math.ceil(1000 / max_framerate)))
    if (infrared := config.get(CONF_INFRARED)) is not None:
        cg.add_define("USE_USB_UVC_INFRARED")
        encoder = await cg.get_variable(infrared[CONF_ENCODER_ID])
        cg.add(var.set_infrared_camera(encoder, *infrared[CONF_RESOLUTION]))
    cg.add_define("USE_USB_UVC")
