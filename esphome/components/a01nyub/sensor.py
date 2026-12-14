import esphome.codegen as cg
from esphome.components import sensor, uart
from esphome.const import DEVICE_CLASS_DISTANCE, ICON_ARROW_EXPAND_VERTICAL
from esphome.types import ConfigType

from . import DOMAIN

DEPENDENCIES = ["uart"]

a01nyub_ns = cg.esphome_ns.namespace("a01nyub")
A01nyubComponent = a01nyub_ns.class_(
    "A01nyubComponent", sensor.Sensor, cg.Component, uart.UARTDevice
)

CONFIG_SCHEMA = sensor.sensor_schema(
    A01nyubComponent,
    kind=sensor.LENGTH_M,
    device_class=DEVICE_CLASS_DISTANCE,
    icon=ICON_ARROW_EXPAND_VERTICAL,
    accuracy_decimals=3,
).extend(uart.UART_DEVICE_SCHEMA)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN,
    baud_rate=9600,
    require_rx=True,
    framing=uart.Framing.F_8N1,
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    await sensor.register_sensor(var, config)
