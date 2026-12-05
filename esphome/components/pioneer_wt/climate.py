import esphome.codegen as cg
from esphome.components import climate, uart
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import DOMAIN, pioneer_wt_ns

DEPENDENCIES = ["uart"]

PioneerWT = pioneer_wt_ns.class_(
    "PioneerWT", climate.Climate, uart.UARTDevice, cg.Component
)

CONFIG_SCHEMA = (
    climate.climate_schema(PioneerWT)
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN,
    baud_rate=115200,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="NONE",
    stop_bits=1,
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    await climate.register_climate(var, config, preferences=False)
