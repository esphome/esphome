"""
Serial Proxy component for ESPHome.

WARNING: This component is EXPERIMENTAL. The API (both Python configuration
and C++ interfaces) may change at any time without following the normal
breaking changes policy. Use at your own risk.

Once the API is considered stable, this warning will be removed.

Provides a proxy to/from a serial interface on the ESPHome device, allowing
Home Assistant to connect to the serial port and send/receive data to/from
an arbitrary serial device.
"""

from dataclasses import dataclass, field

from esphome import pins
import esphome.codegen as cg
from esphome.components import uart
from esphome.components.const import CONF_DTR_PIN, CONF_RTS_PIN
from esphome.components.usb_uart import is_usb_uart_channel
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_NAME, CONF_UART_ID
from esphome.core import CORE, ID, app_lists, core_data_accessor
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@kbx81"]
DEPENDENCIES = ["api", "uart"]

MULTI_CONF = True

serial_proxy_ns = cg.esphome_ns.namespace("serial_proxy")
SerialProxy = serial_proxy_ns.class_("SerialProxy", cg.Component, uart.UARTDevice)
SerialProxyTap = serial_proxy_ns.class_("SerialProxyTap")

api_enums_ns = cg.esphome_ns.namespace("api").namespace("enums")
SerialProxyPortType = api_enums_ns.enum("SerialProxyPortType")
SERIAL_PROXY_PORT_TYPES = SerialProxyPortType.options(
    "TTL", "RS232", "RS485", "USB_SERIAL", prefix="SERIAL_PROXY_PORT_TYPE_"
)

CONF_PORT_TYPE = "port_type"

DOMAIN = "serial_proxy"


@dataclass
class SerialProxyData:
    # Serial proxy id -> the component that taps it
    tap_users: dict[str, str] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, SerialProxyData)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SerialProxy),
            cv.Required(CONF_NAME): cv.string_strict,
            cv.Required(CONF_PORT_TYPE): cv.enum(SERIAL_PROXY_PORT_TYPES, upper=True),
            cv.Optional(CONF_RTS_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_DTR_PIN): pins.gpio_output_pin_schema,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


def _final_validate(config: ConfigType) -> None:
    same_uart = [
        proxy
        for proxy in fv.full_config.get()[DOMAIN]
        if proxy[CONF_UART_ID] == config[CONF_UART_ID]
    ]
    # Grouped CI builds share buses, like the pin check in uart's final validation
    if len(same_uart) > 1 and not CORE.testing_mode:
        # A component holding the port (SerialProxy::try_hold) must find exactly one proxy
        raise cv.Invalid(
            f"{CONF_UART_ID} {config[CONF_UART_ID]} is used by more than one serial_proxy",
            path=[CONF_UART_ID],
        )
    is_usb = is_usb_uart_channel(config[CONF_UART_ID], fv.full_config.get())
    if config[CONF_PORT_TYPE] == "USB_SERIAL" and not is_usb:
        raise cv.Invalid(
            f"{CONF_PORT_TYPE} USB_SERIAL requires {CONF_UART_ID} to be a usb_uart channel"
        )


FINAL_VALIDATE_SCHEMA = _final_validate


def proxy_on_uart(uart_id: ID, full_config: ConfigType) -> ID | None:
    """The id of the serial proxy configured on `uart_id`, or None.

    For a component that needs to hold that proxy's port: call it from to_code with
    CORE.config, together with request_hold(). There is at most one, as the final
    validation of serial_proxy refuses two proxies on one UART.
    """
    return next(
        (
            proxy[CONF_ID]
            for proxy in full_config.get(DOMAIN) or []
            if proxy[CONF_UART_ID] == uart_id
        ),
        None,
    )


def claim_tap(proxy_id: ID, user: str) -> None:
    """Reserve the tap of serial proxy `proxy_id` for `user`. Call from FINAL_VALIDATE_SCHEMA.

    A proxy serves one tap: SerialProxy::set_tap() keeps only the tap set last, so a second
    one would silently take the port's traffic from the first. `user` names the claiming
    component instance in the error, e.g. f"{DOMAIN} {config[CONF_ID]}".

    to_code() later compiles the tap interface in (USE_SERIAL_PROXY_TAP) when any proxy is
    tapped, so the tap component does not add the define itself.
    """
    if (other := _get_data().tap_users.setdefault(proxy_id.id, user)) != user:
        raise cv.Invalid(
            f"serial_proxy {proxy_id} is tapped by both '{other}' and '{user}'. "
            "A serial proxy can only have one tap."
        )


def request_hold() -> None:
    """Compile in the port hold (SerialProxy::try_hold), for a component that uses it."""
    cg.add_define("USE_SERIAL_PROXY_HOLD")


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    uart.request_load_settings()
    # The API addresses a proxy by its index in the constant App list
    cg.add(var.set_instance_index(app_lists.add_to_list("SERIAL_PROXY", var)))
    cg.add(var.set_name(config[CONF_NAME]))
    cg.add(var.set_port_type(config[CONF_PORT_TYPE]))
    # port_type names the electrical interface (a USB RS485 adapter is RS485), so every
    # usb_uart channel reports USB identity whatever port type it declares
    if is_usb_uart_channel(config[CONF_UART_ID], CORE.config):
        await cg.add_variable(var.set_usb_channel, config[CONF_UART_ID])
        cg.add_define("USE_SERIAL_PROXY_USB_IDENTITY")
    if uart.is_host_uart(config[CONF_UART_ID], CORE.config):
        await cg.add_variable(var.set_host_uart, config[CONF_UART_ID])
        cg.add_define("USE_SERIAL_PROXY_HOST_UART")
    cg.add_define("USE_SERIAL_PROXY")
    if _get_data().tap_users:
        # Compiles the tap interface in; without it the port is a plain byte pipe
        cg.add_define("USE_SERIAL_PROXY_TAP")

    await cg.add_pin(var.set_rts_pin, config.get(CONF_RTS_PIN))
    await cg.add_pin(var.set_dtr_pin, config.get(CONF_DTR_PIN))
