from dataclasses import dataclass

import esphome.codegen as cg
from esphome.components import i2c, sensor
import esphome.config_validation as cv
from esphome.const import CONF_HUMIDITY, CONF_MODEL, CONF_TEMPERATURE
from esphome.types import ConfigType

CODEOWNERS = ["@itn3rd77"]
DEPENDENCIES = ["i2c"]

ens210_ns = cg.esphome_ns.namespace("ens210")

ENS210Component = ens210_ns.class_(
    "ENS210Component", cg.PollingComponent, i2c.I2CDevice
)


@dataclass(frozen=True)
class Model:
    part_id: int
    address: int
    conversion_time_ms: int


MODELS = {
    "ENS210": Model(part_id=0x0210, address=0x43, conversion_time_ms=130),
    # 32 ms maximum conversion time, plus margin
    "ENS212": Model(part_id=0x0212, address=0x45, conversion_time_ms=35),
}


def model_schema(model: Model) -> cv.Schema:
    return (
        cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(ENS210Component),
                cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                    kind=sensor.TEMPERATURE
                ),
                cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(kind=sensor.HUMIDITY),
            }
        )
        .extend(cv.polling_component_schema("60s"))
        .extend(i2c.i2c_device_schema(model.address))
    )


CONFIG_SCHEMA = cv.typed_schema(
    {name: model_schema(model) for name, model in MODELS.items()},
    key=CONF_MODEL,
    default_type="ENS210",
    upper=True,
)


async def to_code(config: ConfigType) -> None:
    model = MODELS[config[CONF_MODEL]]
    var = await i2c.new_i2c_component(config, model.part_id, model.conversion_time_ms)

    await sensor.sub_sensors(config, hub=var).each(CONF_TEMPERATURE, CONF_HUMIDITY)
