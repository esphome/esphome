"""Test listener for the gps kit: D lines per GGA/RMC sentence, L load counters, A field ages with `opt`."""

import esphome.codegen as cg
from esphome.components import gps
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["gps"]
CONF_OPT = "opt"

gpsdump_ns = cg.esphome_ns.namespace("gpsdump")
GPSDump = gpsdump_ns.class_("GPSDump", cg.Component, gps.GPSListener)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(GPSDump),
        cv.GenerateID(gps.CONF_GPS_ID): cv.use_id(gps.GPS),
        # compile in field ages, milliseconds and geoid separation, and log them
        cv.Optional(CONF_OPT, default=False): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await gps.register_listener(await cg.get_variable(config[gps.CONF_GPS_ID]), var)
    if config[CONF_OPT]:
        gps.request_field_age()
        gps.request_millisecond()
        gps.request_geoid_separation()
