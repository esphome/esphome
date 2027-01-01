import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.types import ConfigType

AUTO_LOAD = ["ld24xx"]
CODEOWNERS = ["@NovakIrs"]
DEPENDENCIES = ["uart"]
DOMAIN = "ld2410s"
MULTI_CONF = True

CONF_LD2410S_ID = "ld2410s_id"
CONF_DETECTION_STATE = "detection_state"
STANDARD_OUTPUT_DEFINE = "USE_LD2410S_STANDARD_OUTPUT"

ld2410s_ns = cg.esphome_ns.namespace(DOMAIN)
LD2410SComponent = ld2410s_ns.class_("LD2410SComponent", cg.Component, uart.UARTDevice)
Parameter = ld2410s_ns.enum("Parameter", is_class=True)
Threshold = ld2410s_ns.enum("Threshold", is_class=True)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LD2410SComponent),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN,
    require_tx=True,
    require_rx=True,
    baud_rate=115200,
    parity="NONE",
    stop_bits=1,
)


async def to_code(config: ConfigType) -> None:
    # A scan started from the vendor's tool must not be disturbed even without calibration entities
    cg.add_define("USE_LD2410S_CALIBRATION")
    await uart.new_uart_component(config)
