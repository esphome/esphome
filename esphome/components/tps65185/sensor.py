import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_TPS65185_ID, TPS65185, tps65185_ns

DEPENDENCIES = ["tps65185"]

TPS65185TemperatureSensor = tps65185_ns.class_(
    "TPS65185TemperatureSensor",
    sensor.Sensor,
    cg.PollingComponent,
    cg.Parented.template(TPS65185),
)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        TPS65185TemperatureSensor, kind=sensor.TEMPERATURE, accuracy_decimals=0
    )
    .extend({cv.GenerateID(CONF_TPS65185_ID): cv.use_id(TPS65185)})
    .extend(cv.polling_component_schema("60s"))
)


async def to_code(config: ConfigType) -> None:
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    hub = await cg.get_variable(config[CONF_TPS65185_ID])
    cg.add(var.set_parent(hub))
    cg.add(hub.set_temperature_sensor(var))
    cg.add_define("USE_TPS65185_TEMPERATURE")
