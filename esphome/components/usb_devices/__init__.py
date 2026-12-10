import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["usb_host"]
DOMAIN = "usb_devices"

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
    }
).extend(cv.polling_component_schema("60s"))


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
