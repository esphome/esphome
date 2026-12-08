import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import ICON_LIGHTBULB
from esphome.types import ConfigType

from . import CONF_TINYUSB_KEYBOARD_ID, TinyUSBKeyboard

DEPENDENCIES = ["tinyusb_keyboard"]

CONF_CAPSLOCK = "capslock"
CONF_NUMLOCK = "numlock"
CONF_SCROLLLOCK = "scrolllock"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_TINYUSB_KEYBOARD_ID): cv.use_id(TinyUSBKeyboard),
    cv.Optional(CONF_CAPSLOCK): binary_sensor.binary_sensor_schema(icon=ICON_LIGHTBULB),
    cv.Optional(CONF_NUMLOCK): binary_sensor.binary_sensor_schema(icon=ICON_LIGHTBULB),
    cv.Optional(CONF_SCROLLLOCK): binary_sensor.binary_sensor_schema(
        icon=ICON_LIGHTBULB
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_TINYUSB_KEYBOARD_ID])
    cg.add_define("USE_TINYUSB_KEYBOARD_LED_STATE")
    await binary_sensor.sub_binary_sensors(config, hub=hub).each(
        CONF_CAPSLOCK, CONF_NUMLOCK, CONF_SCROLLLOCK
    )
