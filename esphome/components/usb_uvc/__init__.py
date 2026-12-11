import math

import esphome.codegen as cg
from esphome.components import esp32, logger, network, psram
from esphome.components.esp32 import add_idf_component, add_idf_sdkconfig_option
from esphome.components.esp32.const import VARIANT_ESP32P4
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_RESOLUTION, Framework
from esphome.core.entity_helpers import setup_entity
import esphome.final_validate as fv
from esphome.types import ConfigType

DOMAIN = "usb_uvc"
CODEOWNERS = ["@youkorr"]
DEPENDENCIES = ["esp32", "psram"]
AUTO_LOAD = ["camera"]
# camera::Camera is a singleton. The USB host library must have one owner.
CONFLICTS_WITH = ["esp32_camera", "mipi_csi", "usb_host"]

CONF_MAX_FRAMERATE = "max_framerate"
CONF_USB_PERIPHERAL_MAP = "usb_peripheral_map"

usb_uvc_ns = cg.esphome_ns.namespace("usb_uvc")
UsbUvcCamera = usb_uvc_ns.class_("UsbUvcCamera", cg.Component, cg.EntityBase)


def _request_high_performance_networking(config: ConfigType) -> ConfigType:
    network.require_high_performance_networking()
    return config


CONFIG_SCHEMA = cv.All(
    cv.ENTITY_BASE_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(UsbUvcCamera),
            cv.Optional(CONF_RESOLUTION): cv.dimensions,
            cv.Optional(CONF_MAX_FRAMERATE, default="10 fps"): cv.All(
                cv.framerate, cv.Range(min=1, max=60)
            ),
            cv.Optional(CONF_USB_PERIPHERAL_MAP, default=0): cv.one_of(
                0, 1, 2, int=True
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework(Framework.ESP_IDF),
    esp32.only_on_variant(supported=[VARIANT_ESP32P4]),
    _request_high_performance_networking,
)


def _final_validate(config: ConfigType) -> ConfigType:
    if not psram.is_enabled():
        raise cv.Invalid("USB UVC requires enabled PSRAM")
    # On ESP32-P4 map 0 defaults to high speed, map 2 selects full speed.
    if config[CONF_USB_PERIPHERAL_MAP] == 2 and (
        "tinyusb" in fv.full_config.get()
        or logger.configured_hardware_uart() == logger.USB_CDC
    ):
        raise cv.Invalid(
            "USB UVC full-speed host conflicts with TinyUSB or USB_CDC logger; "
            "use the high-speed controller or disable the USB device component",
            path=[CONF_USB_PERIPHERAL_MAP],
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_CAMERA")
    width, height = config.get(CONF_RESOLUTION, (0, 0))
    var = cg.new_Pvariable(
        config[CONF_ID],
        width,
        height,
        math.ceil(1000 / config[CONF_MAX_FRAMERATE]),
        config[CONF_USB_PERIPHERAL_MAP],
    )
    await setup_entity(var, config, "camera")
    await cg.register_component(var, config)

    add_idf_component(name="espressif/esp_video", ref="2.6.0")
    add_idf_component(name="espressif/usb_host_uvc", ref="2.6.1")
    for option, value in {
        "CONFIG_ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE": True,
        "CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE": False,
        "CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE": False,
        "CONFIG_ESP_VIDEO_ENABLE_ISP_VIDEO_DEVICE": False,
        "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE": 8192,
        "CONFIG_UVC_CHECK_PAYLOAD_HEADER_EOH": False,
        "CONFIG_USB_UVC_INIT_TIMEOUT_MS": 500,
        "CONFIG_USB_UVC_VIDEO_DEVICE_URB_SIZE": 0,
        "CONFIG_VFS_SUPPORT_IO": True,
    }.items():
        add_idf_sdkconfig_option(option, value)
