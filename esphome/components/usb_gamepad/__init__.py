"""Wired game controllers on the USB host port, for now only the DualShock 4."""

from esphome import automation
import esphome.codegen as cg
from esphome.components import usb_host
from esphome.components.const import CONF_PID
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts", "@p1ngb4ck"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["usb_host"]
DOMAIN = "usb_gamepad"
MULTI_CONF = True

# The vid and pid of each controller, the same as in find_interface_()
_SUPPORTED_IDS = ((0x054C, 0x05C4), (0x054C, 0x09CC))

CONF_ON_AXIS = "on_axis"
CONF_ON_BUTTON_PRESS = "on_button_press"
CONF_ON_BUTTON_RELEASE = "on_button_release"

usb_gamepad_ns = cg.esphome_ns.namespace("usb_gamepad")
USBGamepad = usb_gamepad_ns.class_("USBGamepad", usb_host.USBClient)
Button = usb_gamepad_ns.enum("Button", is_class=True)
Axis = usb_gamepad_ns.enum("Axis", is_class=True)

_AUTOMATION_LISTS = (
    automation.AutomationList(
        CONF_ON_BUTTON_PRESS, "USB_GAMEPAD_ON_BUTTON_PRESS_COUNT", [(Button, "x")]
    ),
    automation.AutomationList(
        CONF_ON_BUTTON_RELEASE, "USB_GAMEPAD_ON_BUTTON_RELEASE_COUNT", [(Button, "x")]
    ),
    automation.AutomationList(
        CONF_ON_AXIS, "USB_GAMEPAD_ON_AXIS_COUNT", [(Axis, "axis"), (cg.int_, "x")]
    ),
)


def _validate_ids(config: ConfigType) -> ConfigType:
    """Refuse ids that no supported controller has; 0 matches any id."""
    vid = config[usb_host.CONF_VID]
    pid = config[CONF_PID]
    if not any(vid in (0, v) and pid in (0, p) for v, p in _SUPPORTED_IDS):
        supported = ", ".join(f"{v:04X}:{p:04X}" for v, p in _SUPPORTED_IDS)
        raise cv.Invalid(
            f"{vid:04X}:{pid:04X} is not a supported controller. "
            f"Supported ids (vid:pid): {supported}"
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(USBGamepad),
            # 0 takes the first supported controller that is plugged in
            cv.Optional(usb_host.CONF_VID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_PID, default=0): cv.hex_uint16_t,
            cv.Optional(CONF_ON_BUTTON_PRESS): automation.validate_automation(),
            cv.Optional(CONF_ON_BUTTON_RELEASE): automation.validate_automation(),
            cv.Optional(CONF_ON_AXIS): automation.validate_automation(),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_ids,
    # The USB host library of ESP-IDF 5 can report a wrong length for the interrupt transfers of a controller.
    # ESP-IDF 6.0 uses the same library as 6.1, but was not tested.
    cv.require_framework_version(
        esp_idf=cv.Version(6, 1, 0), esp32_arduino=cv.Version(4, 0, 0)
    ),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID], config[usb_host.CONF_VID], config[CONF_PID])
    await cg.register_component(var, config)
    await automation.build_automation_lists(var, config, _AUTOMATION_LISTS)
