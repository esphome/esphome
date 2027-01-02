import esphome.codegen as cg
from esphome.components import i2c, sensor, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_BASELINE,
    CONF_ECO2,
    CONF_HUMIDITY,
    CONF_TEMPERATURE,
    CONF_TVOC,
    CONF_UPDATE_INTERVAL,
    CONF_VERSION,
    ICON_MOLECULE_CO2,
    ICON_RESTART,
)
from esphome.types import ConfigType

AUTO_LOAD = ["text_sensor"]
CODEOWNERS = ["@habbie"]
DEPENDENCIES = ["i2c"]

ccs811_ns = cg.esphome_ns.namespace("ccs811")
CCS811Component = ccs811_ns.class_(
    "CCS811Component", cg.PollingComponent, i2c.I2CDevice
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CCS811Component),
            cv.Optional(CONF_ECO2): sensor.sensor_schema(
                kind=sensor.CARBON_DIOXIDE, icon=ICON_MOLECULE_CO2
            ),
            cv.Optional(CONF_TVOC): sensor.sensor_schema(kind=sensor.VOC_PPB),
            cv.Optional(CONF_VERSION): text_sensor.text_sensor_schema(
                icon=ICON_RESTART
            ),
            cv.Optional(CONF_BASELINE): cv.hex_uint16_t,
            cv.Optional(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_HUMIDITY): cv.use_id(sensor.Sensor),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(
        {
            # The sensor makes a new eCO2/TVOC reading at most once a second
            cv.Optional(CONF_UPDATE_INTERVAL, default="60s"): cv.time_period_range(
                cv.poll_update_interval, min="1s"
            ),
        }
    )
    .extend(i2c.i2c_device_schema(0x5A))
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    await sensor.sub_sensors(config, hub=var).each(CONF_ECO2, CONF_TVOC)

    await text_sensor.sub_text_sensors(config, hub=var)(CONF_VERSION)

    cg.add_optional(var.set_baseline, config.get(CONF_BASELINE))

    await cg.add_variable(var.set_temperature_sensor, config.get(CONF_TEMPERATURE))
    await cg.add_variable(var.set_humidity_sensor, config.get(CONF_HUMIDITY))
