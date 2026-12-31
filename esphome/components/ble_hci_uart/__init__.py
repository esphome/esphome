"""Use an external Bluetooth controller on a UART (HCI H4) as the controller of esp32_ble."""

from esphome import pins
import esphome.codegen as cg
from esphome.components import uart
from esphome.components.const import CONF_RTS_PIN
import esphome.config_validation as cv
from esphome.const import CONF_FLOW_CONTROL_PIN, CONF_ID, CONF_UART_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@Yagoor"]
DEPENDENCIES = ["esp32", "uart"]
DOMAIN = "ble_hci_uart"

CONF_CTS_PIN = "cts_pin"

hci_uart_ns = cg.esphome_ns.namespace("ble_hci_uart")
HCIUART = hci_uart_ns.class_("HCIUART", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(HCIUART),
        cv.GenerateID(CONF_UART_ID): cv.use_id(uart.IDFUARTComponent),
        cv.Required(CONF_RTS_PIN): pins.internal_gpio_output_pin_number,
        cv.Required(CONF_CTS_PIN): pins.internal_gpio_input_pin_number,
    }
).extend(cv.COMPONENT_SCHEMA)

_UART_SCHEMA = uart.final_validate_device_schema(
    DOMAIN,
    require_tx=True,
    require_rx=True,
    data_bits=8,
    parity="NONE",
    stop_bits=1,
)


def _check_bus(uart_config: ConfigType) -> ConfigType:
    if CONF_FLOW_CONTROL_PIN in uart_config:
        raise cv.Invalid(
            f"{CONF_FLOW_CONTROL_PIN} is for RS485; {DOMAIN} takes {CONF_RTS_PIN} and {CONF_CTS_PIN}"
        )
    if uart_config.get(uart.CONF_RX_TIMEOUT) == 0:
        # A short reply would stay in the FIFO
        raise cv.Invalid(f"{DOMAIN} needs a {uart.CONF_RX_TIMEOUT} above 0")
    return uart_config


def _final_validate(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    if "esp32_ble" not in full_config:
        raise cv.Invalid(f"{DOMAIN} needs esp32_ble")
    if "esp32_hosted" in full_config:
        raise cv.Invalid(
            "esp32_hosted already provides the Bluetooth controller; remove one of them"
        )
    _UART_SCHEMA(config)
    uart.claim_exclusive(config, DOMAIN)
    fv.id_declaration_match_schema(_check_bus)(config[CONF_UART_ID])


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BLE_HCI_UART")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_uart(await cg.get_variable(config[CONF_UART_ID])))
    cg.add(var.set_rts_pin(config[CONF_RTS_PIN]))
    cg.add(var.set_cts_pin(config[CONF_CTS_PIN]))
