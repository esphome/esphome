"""Sensors that get their name on the device, before and during setup()."""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE, app_lists
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/tests"]
AUTO_LOAD = ["sensor"]
MULTI_CONF = True

CONF_BOOT_NAME = "boot_name"

runtime_entity_ns = cg.esphome_ns.namespace("runtime_entity")
RuntimeSensor = runtime_entity_ns.class_("RuntimeSensor", sensor.Sensor, cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(RuntimeSensor),
        cv.Required(CONF_BOOT_NAME): cv.string_strict,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    app_lists.add_entity("sensor", var)
    CORE.register_platform_component("sensor", var)
    await cg.register_component(var, config)
    if boot_name := config[CONF_BOOT_NAME]:
        cg.add(var.configure(boot_name))
