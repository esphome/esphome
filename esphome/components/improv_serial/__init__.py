import esphome.codegen as cg
from esphome.components import improv_base, uart, wifi
from esphome.components.esp32 import VARIANT_ESP32S3, get_esp32_variant
from esphome.components.logger import DOMAIN as LOGGER_DOMAIN, USB_CDC, request_console
import esphome.config_validation as cv
from esphome.const import CONF_BAUD_RATE, CONF_HARDWARE_UART, CONF_UART_ID, CONF_WIFI
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

AUTO_LOAD = ["improv_base"]
CODEOWNERS = ["@esphome/core"]
DEPENDENCIES = ["logger", "network"]
DOMAIN = "improv_serial"

improv_serial_ns = cg.esphome_ns.namespace("improv_serial")

ImprovSerialComponent = improv_serial_ns.class_("ImprovSerialComponent", cg.Component)

# One host frame at a time; the largest (Wi-Fi settings) is 110 bytes and the ring keeps one slot free
CONSOLE_RX_BUFFER_SIZE = 128

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ImprovSerialComponent),
            # YAML only: rewiring Improv onto another UART is not a knob for a
            # visual editor and the device builder must not expose it
            cv.Optional(CONF_UART_ID, visibility=cv.Visibility.YAML_ONLY): cv.use_id(
                uart.UARTComponent
            ),
        }
    )
    .extend(improv_base.IMPROV_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


_UART_FINAL_VALIDATE = uart.final_validate_device_schema(
    DOMAIN, require_tx=True, require_rx=True
)


def validate_transport(config: ConfigType) -> None:
    if CONF_UART_ID in config:
        # A dedicated UART bus is used; the logger's serial settings are irrelevant,
        # but the bus itself must be bidirectional and not claimed by another device
        _UART_FINAL_VALIDATE(config)
        return
    # The host logger has no serial port for Improv to share
    if CORE.is_host:
        raise cv.Invalid("improv_serial on the host platform requires uart_id")
    logger_conf = fv.full_config.get()[LOGGER_DOMAIN]
    if logger_conf[CONF_BAUD_RATE] == 0:
        raise cv.Invalid("improv_serial requires the logger baud_rate to be not 0")
    if CORE.is_esp32 and (
        logger_conf[CONF_HARDWARE_UART] == USB_CDC
        and get_esp32_variant() == VARIANT_ESP32S3
    ):
        raise cv.Invalid(
            "improv_serial does not support the selected logger hardware_uart"
        )


FINAL_VALIDATE_SCHEMA = validate_transport


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)
    await improv_base.setup_improv_core(var, config)
    cg.add_define("USE_IMPROV_SERIAL")
    if CONF_WIFI in CORE.config:
        wifi.request_network_list_scan()
    if (uart_id := config.get(CONF_UART_ID)) is not None:
        await cg.add_variable(var.set_uart, uart_id)
        cg.add_define("USE_IMPROV_SERIAL_UART")
    # The Zephyr logger has no console, so Improv there stays a no-op
    elif not CORE.using_zephyr:
        request_console(CONSOLE_RX_BUFFER_SIZE)
