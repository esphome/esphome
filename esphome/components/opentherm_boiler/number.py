import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import CONF_ID, DEVICE_CLASS_TEMPERATURE, UNIT_CELSIUS, UNIT_PERCENT
from esphome.types import ConfigType

from . import CONF_CH_SETPOINT, CONF_OPENTHERM_BOILER_ID, OpenthermBoilerHub

CONF_RELATIVE_MODULATION_LEVEL = "relative_modulation_level"

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
    cv.GenerateID(CONF_OPENTHERM_BOILER_ID): cv.use_id(OpenthermBoilerHub),
    cv.Optional(CONF_RELATIVE_MODULATION_LEVEL): number.number_schema(
        number.ApplyNumber, unit_of_measurement=UNIT_PERCENT, icon="mdi:percent"
    ),
    # Simulates a thermostat writing CH_SETPOINT, for exercising the ch_setpoint sensor without a
    # real OpenTherm bus connected.
    cv.Optional(CONF_CH_SETPOINT): number.number_schema(
        number.ApplyNumber,
        unit_of_measurement=UNIT_CELSIUS,
        device_class=DEVICE_CLASS_TEMPERATURE,
        icon="mdi:thermometer",
    ),
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_OPENTHERM_BOILER_ID])
    numbers = number.sub_numbers(config, parent=hub)
    await numbers(
        CONF_RELATIVE_MODULATION_LEVEL,
        None,
        min_value=0,
        max_value=100,
        step=1,
        apply="set_modulation_level(value)",
        publish="after",
    )
    await numbers(
        CONF_CH_SETPOINT,
        None,
        min_value=0,
        max_value=100,
        step=0.1,
        apply="set_ch_setpoint(value)",
        publish="after",
    )
