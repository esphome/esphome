import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_APPARENT_POWER,
    CONF_CURRENT,
    CONF_CURRENT_RESISTOR,
    CONF_POWER,
    CONF_POWER_FACTOR,
    CONF_VOLTAGE,
    CONF_VOLTAGE_DIVIDER,
)
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]

hlw8032_ns = cg.esphome_ns.namespace("hlw8032")
HLW8032Component = hlw8032_ns.class_("HLW8032Component", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HLW8032Component),
            cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE, accuracy_decimals=1
            ),
            cv.Optional(CONF_CURRENT): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=2
            ),
            cv.Optional(CONF_POWER): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=1
            ),
            cv.Optional(CONF_APPARENT_POWER): sensor.sensor_schema(
                kind=sensor.APPARENT_POWER, accuracy_decimals=1
            ),
            cv.Optional(CONF_POWER_FACTOR): sensor.sensor_schema(
                kind=sensor.POWER_FACTOR, accuracy_decimals=2
            ),
            cv.Optional(CONF_CURRENT_RESISTOR, default=0.001): cv.All(
                cv.resistance, cv.Range(min=0, min_included=False)
            ),
            cv.Optional(CONF_VOLTAGE_DIVIDER, default=1.720): cv.positive_float,
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "hlw8032", baud_rate=4800, require_rx=True, data_bits=8, parity="EVEN"
)


async def to_code(config: ConfigType) -> None:
    # Current per unit of the current register ratio: 1 / the resistor in mΩ
    var = await uart.new_uart_component(
        config,
        config[CONF_VOLTAGE_DIVIDER],
        1 / (config[CONF_CURRENT_RESISTOR] * 1000),
    )

    await sensor.sub_sensors(config, hub=var).each(
        CONF_VOLTAGE, CONF_CURRENT, CONF_POWER, CONF_APPARENT_POWER, CONF_POWER_FACTOR
    )
