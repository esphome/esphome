import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_CALIBRATION, CONF_SENSOR
from esphome.types import ConfigType

ntc_ns = cg.esphome_ns.namespace("ntc")
NTC = ntc_ns.class_("NTC", cg.Component, sensor.Sensor)

CONFIG_SCHEMA = (
    sensor.sensor_schema(NTC, kind=sensor.TEMPERATURE)
    .extend(
        {
            cv.Required(CONF_SENSOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_CALIBRATION): sensor.ntc_process_calibration,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)

    await cg.add_variable(var.set_source_sensor, config[CONF_SENSOR])
    calib = config[CONF_CALIBRATION]
    cg.add(var.set_a(calib[sensor.CONF_A]))
    cg.add(var.set_b(calib[sensor.CONF_B]))
    cg.add(var.set_c(calib[sensor.CONF_C]))
