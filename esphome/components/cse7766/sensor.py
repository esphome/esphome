import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_APPARENT_POWER,
    CONF_CURRENT,
    CONF_ENERGY,
    CONF_POWER,
    CONF_POWER_FACTOR,
    CONF_REACTIVE_POWER,
    CONF_VOLTAGE,
)
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]

cse7766_ns = cg.esphome_ns.namespace("cse7766")
CSE7766Component = cse7766_ns.class_("CSE7766Component", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CSE7766Component),
            cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE, accuracy_decimals=1
            ),
            cv.Optional(CONF_CURRENT): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=2
            ),
            cv.Optional(CONF_POWER): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=1
            ),
            cv.Optional(CONF_ENERGY): sensor.sensor_schema(
                kind=sensor.ENERGY_WH, accuracy_decimals=3
            ),
            cv.Optional(CONF_APPARENT_POWER): sensor.sensor_schema(
                kind=sensor.APPARENT_POWER, accuracy_decimals=1
            ),
            cv.Optional(CONF_REACTIVE_POWER): sensor.sensor_schema(
                kind=sensor.REACTIVE_POWER, accuracy_decimals=1
            ),
            cv.Optional(CONF_POWER_FACTOR): sensor.sensor_schema(
                kind=sensor.POWER_FACTOR, accuracy_decimals=2
            ),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)
FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "cse7766",
    baud_rate=4800,
    require_rx=True,
    data_bits=8,
    parity="EVEN",
    stop_bits=1,
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    await sensor.sub_sensors(config, hub=var).each(
        CONF_VOLTAGE,
        CONF_CURRENT,
        CONF_POWER,
        CONF_ENERGY,
        CONF_APPARENT_POWER,
        CONF_REACTIVE_POWER,
        CONF_POWER_FACTOR,
    )
