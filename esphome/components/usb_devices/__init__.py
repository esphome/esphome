import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["usb_host"]
DOMAIN = "usb_devices"

CONF_MAX_DEVICES = "max_devices"
CONF_USB_DEVICES_ID = "usb_devices_id"
ICON_USB = "mdi:usb"

usb_devices_ns = cg.esphome_ns.namespace("usb_devices")
USBDevices = usb_devices_ns.class_("USBDevices", cg.PollingComponent)

# The text sensors of the device slots, registered by the text_sensor platform
register_device_text_sensor = cg.slot_list(
    "USB_DEVICES_SLOT_COUNT", "register_device_text_sensor", DOMAIN
)

# update_interval is the fallback rescan; connects and disconnects are picked up immediately
CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(USBDevices),
        # Every connected device holds a host channel: 8 on the ESP32-S2 and S3, 16 on the ESP32-P4
        cv.Optional(CONF_MAX_DEVICES, default=8): cv.int_range(min=1, max=16),
    }
).extend(cv.polling_component_schema("60s"))


async def to_code(config: ConfigType) -> None:
    cg.add_define("USB_DEVICES_MAX_DEVICES", config[CONF_MAX_DEVICES])
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
