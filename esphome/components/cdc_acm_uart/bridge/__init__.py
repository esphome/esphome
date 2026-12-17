from esphome import pins
import esphome.codegen as cg
from esphome.components import esp32, uart, usb_cdc_acm
from esphome.components.bridge import DOMAIN as BRIDGE_DOMAIN
from esphome.components.const import CONF_DTR_PIN, CONF_RTS_PIN
from esphome.components.esp32 import VARIANT_ESP32P4, VARIANT_ESP32S2, VARIANT_ESP32S3
import esphome.config_validation as cv
from esphome.const import CONF_DEBUG, CONF_ID, CONF_UART_ID
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@kbx81"]
DEPENDENCIES = ["tinyusb", "uart", "usb_cdc_acm"]

CONF_LINE_STATE_MODE = "line_state_mode"
CONF_USB_CDC_ACM_ID = "usb_cdc_acm_id"

LINE_STATE_MODE_DIRECT = "direct"
LINE_STATE_MODE_EXCLUSIVE = "exclusive"

cdc_acm_uart_ns = cg.esphome_ns.namespace("cdc_acm_uart")
CDCACMUARTBridge = cdc_acm_uart_ns.class_("CDCACMUARTBridge", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CDCACMUARTBridge),
            cv.Required(CONF_UART_ID): cv.use_id(uart.IDFUARTComponent),
            cv.Required(CONF_USB_CDC_ACM_ID): cv.use_id(usb_cdc_acm.USBCDCACMInstance),
            cv.Optional(CONF_DTR_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_RTS_PIN): pins.gpio_output_pin_schema,
            cv.Optional(
                CONF_LINE_STATE_MODE, default=LINE_STATE_MODE_DIRECT
            ): cv.one_of(LINE_STATE_MODE_DIRECT, LINE_STATE_MODE_EXCLUSIVE, lower=True),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    # Narrower than usb_cdc_acm's variant list on purpose: S31/H4 untested on
    # hardware; extend once verified.
    esp32.only_on_variant(
        supported=[VARIANT_ESP32P4, VARIANT_ESP32S2, VARIANT_ESP32S3],
    ),
)


def _reject_debug(uart_conf: ConfigType) -> ConfigType:
    # The worker tasks use the IDF driver directly, so the uart debugger never sees
    # bridge traffic and its dummy_receiver would drain RX bytes on the main loop.
    if CONF_DEBUG in uart_conf:
        raise cv.Invalid(
            "A bridged UART cannot use 'debug'; the bridge bypasses the UART "
            "component's read/write path.",
            [CONF_DEBUG],
        )
    return uart_conf


def _final_validate(config: ConfigType) -> None:
    # Before the claim, which rejects only a dummy_receiver, not the whole debug block.
    fv.id_declaration_match_schema(_reject_debug)(config[CONF_UART_ID])
    # Bridges of any platform must own their interfaces exclusively; shared ring
    # buffers and overwritten callbacks would corrupt both streams silently. The
    # bridge domain owns the claims, so all bridge platforms share them.
    # Other components bind either interface through uart_id (the CDC instance is
    # itself a uart::UARTComponent) or usb_cdc_acm_id and would race the worker tasks.
    # Bare `id:` references (a uart.write action) cannot be distinguished; not caught.
    uart.claim_exclusive(config, BRIDGE_DOMAIN)
    uart.claim_exclusive(config, BRIDGE_DOMAIN, CONF_USB_CDC_ACM_ID)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    uart_component = await cg.get_variable(config[CONF_UART_ID])
    usb_cdc = await cg.get_variable(config[CONF_USB_CDC_ACM_ID])
    var = cg.new_Pvariable(config[CONF_ID], uart_component, usb_cdc)
    await cg.register_component(var, config)

    await cg.add_pin(var.set_dtr_pin, config.get(CONF_DTR_PIN))
    await cg.add_pin(var.set_rts_pin, config.get(CONF_RTS_PIN))
    if config[CONF_LINE_STATE_MODE] == LINE_STATE_MODE_EXCLUSIVE:
        cg.add(var.set_exclusive_line_state(True))
