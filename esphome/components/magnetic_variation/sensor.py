import esphome.codegen as cg
from esphome.components import sensor, time
import esphome.config_validation as cv
from esphome.const import (
    CONF_ALTITUDE,
    CONF_LATITUDE,
    CONF_LONGITUDE,
    CONF_TIME_ID,
    STATE_CLASS_MEASUREMENT_ANGLE,
    UNIT_DEGREES,
)
from esphome.types import ConfigType

CONF_UPDATE_DISTANCE = "update_distance"

magnetic_variation_ns = cg.esphome_ns.namespace("magnetic_variation")
MagneticVariationSensor = magnetic_variation_ns.class_(
    "MagneticVariationSensor", sensor.Sensor, cg.Component
)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        MagneticVariationSensor,
        unit_of_measurement=UNIT_DEGREES,
        icon="mdi:compass-outline",
        accuracy_decimals=1,
        state_class=STATE_CLASS_MEASUREMENT_ANGLE,
    )
    .extend(
        {
            cv.Required(CONF_LATITUDE): cv.use_id(sensor.Sensor),
            cv.Required(CONF_LONGITUDE): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_ALTITUDE): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_UPDATE_DISTANCE, default="10km"): cv.All(
                cv.distance, cv.float_range(min=0.0)
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    cg.add(var.set_latitude_sensor(await cg.get_variable(config[CONF_LATITUDE])))
    cg.add(var.set_longitude_sensor(await cg.get_variable(config[CONF_LONGITUDE])))
    if altitude := config.get(CONF_ALTITUDE):
        cg.add(var.set_altitude_sensor(await cg.get_variable(altitude)))
    if time_id := config.get(CONF_TIME_ID):
        cg.add(var.set_time(await cg.get_variable(time_id)))
    cg.add(var.set_update_distance(config[CONF_UPDATE_DISTANCE]))
