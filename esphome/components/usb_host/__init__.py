from dataclasses import dataclass
import itertools
import logging
from typing import NamedTuple

import esphome.codegen as cg
from esphome.components.const import CONF_MANUFACTURER, CONF_MAX_PACKET_SIZE, CONF_PID
from esphome.components.esp32 import (
    VARIANT_ESP32H4,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    RawSdkconfigValue,
    add_idf_component,
    add_idf_sdkconfig_option,
    get_esp32_variant,
    idf_version,
    only_on_variant,
    require_idf_version,
    set_idf_sdkconfig_default,
    user_sdkconfig_bool,
)
from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_CHANNELS,
    CONF_DEVICES,
    CONF_HARDWARE_UART,
    CONF_ID,
)
from esphome.core import CORE, core_data_accessor
from esphome.cpp_generator import MockObj
from esphome.cpp_types import Component
import esphome.final_validate as fv
from esphome.helpers import cpp_u16string_escape
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

AUTO_LOAD = ["bytebuffer"]
CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["esp32"]
usb_host_ns = cg.esphome_ns.namespace("usb_host")
USBHost = usb_host_ns.class_("USBHost", Component)
USBClient = usb_host_ns.class_("USBClient", Component)
DOMAIN = "usb_host"
CONF_JTAG_PORT = "jtag_port"
CONF_DUAL_PORT = "dual_port"
CONF_VID = "vid"
CONF_PRODUCT = "product"
CONF_INTERFACE_DESCRIPTION = "interface_description"
CONF_ENABLE_HUBS = "enable_hubs"
CONF_MAX_TRANSFER_REQUESTS = "max_transfer_requests"
CONF_FULL_SPEED_ONLY = "full_speed_only"


@dataclass
class UsbHostData:
    # Largest periodic IN and OUT packets other components asked FIFO space for
    periodic_fifo_in: int = 0
    periodic_fifo_out: int = 0
    max_packet_size: int = 64
    jtag_port: bool = False
    dual_port: bool = False
    # Largest control transfer other components asked for
    control_transfer_size: int = 0


_get_data = core_data_accessor(DOMAIN, UsbHostData)


# VID/PID set to 0 or `None` strings are wildcards
_FILTER_WILDCARDS = {
    CONF_VID: 0,
    CONF_PID: 0,
    CONF_MANUFACTURER: None,
    CONF_PRODUCT: None,
    CONF_INTERFACE_DESCRIPTION: None,
}


def usb_device_schema(
    cls=USBClient, vid: int | None = None, pid: int | None = None
) -> cv.Schema:
    schema = cv.COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(cls),
        }
    )
    if vid:
        schema = schema.extend({cv.Optional(CONF_VID, default=vid): cv.hex_uint16_t})
    else:
        schema = schema.extend({cv.Required(CONF_VID): cv.hex_uint16_t})
    if pid:
        schema = schema.extend({cv.Optional(CONF_PID, default=pid): cv.hex_uint16_t})
    else:
        schema = schema.extend({cv.Required(CONF_PID): cv.hex_uint16_t})

    return schema.extend(
        {
            cv.Optional(CONF_MANUFACTURER): cv.string_strict,
            cv.Optional(CONF_PRODUCT): cv.string_strict,
            cv.Optional(CONF_INTERFACE_DESCRIPTION): cv.string_strict,
        }
    )


def _clients_overlap(first: ConfigType, second: ConfigType) -> bool:
    # Two entries overlap when no field they both constrain tells them apart
    for key, wildcard in _FILTER_WILDCARDS.items():
        a = first.get(key)
        b = second.get(key)
        if wildcard not in (a, b) and a != b:
            return False
    return True


def validate_usb_clients(configs: list[ConfigType]) -> list[ConfigType]:
    for first, second in itertools.combinations(configs, 2):
        if _clients_overlap(first, second):
            raise cv.Invalid(
                f"USB configs overlap: {first[CONF_ID]}, {second[CONF_ID]}"
            )
    return configs


def _final_validate(config: ConfigType) -> None:
    # Any two overlapping clients could otherwise open the same device
    devices = config.get(CONF_DEVICES) or []
    uarts = fv.full_config.get().get("usb_uart") or []
    validate_usb_clients(devices)
    validate_usb_clients(uarts)
    # Each usb_uart channel holds one of its device's slots while its input waits, and the next transfer is
    # submitted before that slot is freed, so a device needs one spare
    needed = max((len(uart[CONF_CHANNELS]) + 1 for uart in uarts), default=0)
    if uarts and config[CONF_MAX_TRANSFER_REQUESTS] < needed:
        raise cv.Invalid(
            f"usb_uart needs {CONF_MAX_TRANSFER_REQUESTS} of at least {needed}, one more than its channels",
            path=[CONF_MAX_TRANSFER_REQUESTS],
        )
    # Remove before 2027.10.0, then pool devices and uarts in one validate_usb_clients call
    for device, uart in itertools.product(devices, uarts):
        if not _clients_overlap(device, uart):
            continue
        # The device matches nothing the usb_uart entry does not already claim
        redundant = all(
            uart.get(key) in (wildcard, device.get(key))
            for key, wildcard in _FILTER_WILDCARDS.items()
        )
        _LOGGER.warning(
            "usb_host device '%s' matches the same USB device as usb_uart '%s'; %s. "
            "This will be an error in 2027.10.0",
            device[CONF_ID],
            uart[CONF_ID],
            "remove it from usb_host devices"
            if redundant
            else "narrow its filter so it no longer matches that device",
        )
    # jtag_port takes the USB JTAG unit's pins, so a logger on it would send nothing
    logger = fv.full_config.get().get("logger") or {}
    if (
        config.get(CONF_JTAG_PORT)
        and logger.get(CONF_HARDWARE_UART) == "USB_SERIAL_JTAG"
        and logger.get(CONF_BAUD_RATE) != 0
    ):
        _LOGGER.warning(
            "usb_host '%s' takes the USB JTAG pins, so logs on the logger's hardware_uart "
            "USB_SERIAL_JTAG will not be seen; set the logger's hardware_uart to UART0, or its baud_rate to 0",
            CONF_JTAG_PORT,
        )
    _reconcile_fifo()


FINAL_VALIDATE_SCHEMA = _final_validate


class FifoGeometry(NamedTuple):
    """FIFO lines of the USB host controller usb_host_install() picks on a variant."""

    # Nominal depth ESP-IDF scales its splits by, picked from the PHY type: 256 on full-speed, 1024 on high-speed
    depth: int
    # GHWCFG3 depth: the lines left for RX, NPTX and PTX once EPINFO takes 4 per endpoint direction
    usable: int
    # Largest bulk OUT packet at the controller's speed; ESP-IDF rejects bulk endpoints larger than NPTX
    bulk_mps: int

    @property
    def nptx(self) -> int:
        """NPTX lines of a custom split: one bulk packet."""
        return self.bulk_mps // FIFO_LINE_BYTES

    @property
    def ptx_min(self) -> int:
        return self.depth // 8

    @property
    def rx_min(self) -> int:
        return self.depth // 8 + FIFO_RX_STATUS_LINES

    def bias_split(self, bias: str | None) -> tuple[int, int, int]:
        """(RX, NPTX, PTX) lines ESP-IDF picks for a CONFIG_USB_HOST_HW_BUFFER_BIAS_* option."""
        nptx = self.depth // 16
        if bias == "CONFIG_USB_HOST_HW_BUFFER_BIAS_IN":
            return self.usable - nptx - self.ptx_min, nptx, self.ptx_min
        if bias == "CONFIG_USB_HOST_HW_BUFFER_BIAS_PERIODIC_OUT":
            return self.rx_min, nptx, self.usable - nptx - self.rx_min
        nptx = self.depth // 4
        return self.usable - nptx - self.ptx_min, nptx, self.ptx_min


FIFO_LINE_BYTES = 4
FIFO_RX_STATUS_LINES = 2
FIFO_BIAS_OPTIONS = (
    "CONFIG_USB_HOST_HW_BUFFER_BIAS_IN",
    "CONFIG_USB_HOST_HW_BUFFER_BIAS_PERIODIC_OUT",
)
# Full-speed: 256 lines, 7 endpoints
FIFO_GEOMETRY_FULL_SPEED = FifoGeometry(depth=256, usable=200, bulk_mps=64)
# usb_host_install() takes the high-speed controller on the P4, unless jtag_port is set, and the only one elsewhere
FIFO_GEOMETRY = {
    VARIANT_ESP32S2: FIFO_GEOMETRY_FULL_SPEED,
    VARIANT_ESP32S3: FIFO_GEOMETRY_FULL_SPEED,
    # High-speed: 1024 lines, 16 endpoints
    VARIANT_ESP32P4: FifoGeometry(depth=1024, usable=896, bulk_mps=512),
}
# usb_host_config_t::fifo_settings_custom; USB host is not reliable on older releases
FIFO_CUSTOM_MIN_IDF = cv.Version(5, 5, 0)


def request_periodic_fifo(in_bytes: int = 0, out_bytes: int = 0) -> None:
    """Request FIFO space for the largest periodic IN/OUT packet. Call from CONFIG_SCHEMA validation."""
    data = _get_data()
    data.periodic_fifo_in = max(data.periodic_fifo_in, in_bytes)
    data.periodic_fifo_out = max(data.periodic_fifo_out, out_bytes)


# CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE; large enough for the configuration descriptor of most devices
CONTROL_TRANSFER_SIZE_DEFAULT = 1024
CONTROL_TRANSFER_SIZE_OPTION = "CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE"


def request_control_transfer_size(size: int) -> None:
    """Request room for a control transfer of `size` bytes, such as a long configuration descriptor.

    Call from CONFIG_SCHEMA validation. A device whose configuration descriptor does not fit is not enumerated.
    """
    data = _get_data()
    data.control_transfer_size = max(data.control_transfer_size, size)


def control_transfer_size() -> int:
    """The control transfer size usb_host sets unless the user set one: the default or the largest request."""
    return max(CONTROL_TRANSFER_SIZE_DEFAULT, _get_data().control_transfer_size)


def _set_control_transfer_size() -> None:
    """Set the control transfer size, or keep the user's value and warn when a client asked for more."""
    size = control_transfer_size()
    set_idf_sdkconfig_default(CONTROL_TRANSFER_SIZE_OPTION, size)
    option = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][CONTROL_TRANSFER_SIZE_OPTION]
    if not isinstance(option, RawSdkconfigValue):
        return
    requested = _get_data().control_transfer_size
    if option.value.isdecimal() and int(option.value) < requested:
        _LOGGER.warning(
            "%s is set to %s in sdkconfig_options, but a component asks for %d. "
            "A device with a longer configuration descriptor is not detected.",
            CONTROL_TRANSFER_SIZE_OPTION,
            option.value,
            requested,
        )


def _fifo_lines(size: int) -> int:
    return -(-size // FIFO_LINE_BYTES)


def _bias_option() -> str | None:
    return next((o for o in FIFO_BIAS_OPTIONS if user_sdkconfig_bool(o)), None)


def _split_for(
    geometry: FifoGeometry, controller: str, data: UsbHostData, hint: str = ""
) -> tuple[int, int, int] | None:
    """(RX, NPTX, PTX) lines on one controller for the requests, or None when its default split fits them."""
    in_bytes, out_bytes = data.periodic_fifo_in, data.periodic_fifo_out
    rx = _fifo_lines(in_bytes) + FIFO_RX_STATUS_LINES
    ptx = _fifo_lines(out_bytes)
    bias = _bias_option()
    default_rx, _, default_ptx = geometry.bias_split(bias)
    if rx <= default_rx and ptx <= default_ptx:
        return None
    if bias:
        raise cv.Invalid(
            f"The requested USB packets don't fit the FIFO split {bias} selects; remove it from "
            "sdkconfig_options so usb_host can size the FIFO"
        )
    rx = max(geometry.rx_min, rx)
    ptx = max(geometry.ptx_min, ptx)
    spare = geometry.usable - geometry.nptx - rx - ptx
    if spare < 0:
        raise cv.Invalid(
            f"The requested USB packets need {(rx + ptx + geometry.nptx) * FIFO_LINE_BYTES} bytes of USB FIFO, "
            f"but {controller} has {geometry.usable * FIFO_LINE_BYTES} usable{hint}"
        )
    # Devices may declare a larger max packet size, so the requested directions share the rest
    if in_bytes and out_bytes:
        rx += spare // 2
        ptx += spare - spare // 2
    elif out_bytes:
        ptx += spare
    else:
        rx += spare
    return rx, geometry.nptx, ptx


def fifo_split() -> tuple[int, int, int] | None:
    """(RX, NPTX, PTX) lines for the requests with one root port, or None when the default split fits them."""
    data = _get_data()
    if data.dual_port or not (data.periodic_fifo_in or data.periodic_fifo_out):
        return None
    controller = f"the {get_esp32_variant()}"
    if data.jtag_port:
        geometry = FIFO_GEOMETRY_FULL_SPEED
        controller += "'s full-speed controller"
    elif (geometry := FIFO_GEOMETRY.get(get_esp32_variant())) is None:
        return None
    return _split_for(geometry, controller, data)


def port_fifo_splits() -> tuple[tuple[int, int, int] | None, ...]:
    """With dual_port, the split of root port 0 (high-speed) and 1 (full-speed), each None when its default fits.

    A device can be plugged into either port, so every request is sized for both.
    """
    data = _get_data()
    if not data.dual_port or not (data.periodic_fifo_in or data.periodic_fifo_out):
        return (None, None)
    return (
        _split_for(
            FIFO_GEOMETRY[VARIANT_ESP32P4],
            "the ESP32-P4's high-speed controller",
            data,
        ),
        _split_for(
            FIFO_GEOMETRY_FULL_SPEED,
            "the ESP32-P4's full-speed controller",
            data,
            f". With '{CONF_DUAL_PORT}' a device can be on either port: use a smaller audio format, or remove "
            f"'{CONF_DUAL_PORT}' to use only the high-speed port",
        ),
    )


def _reconcile_fifo() -> None:
    for port, split in enumerate(port_fifo_splits()):
        if split is None:
            continue
        rx, nptx, ptx = split
        cg.add_define(f"USE_USB_HOST_FIFO_PORT{port}_CONFIG")
        cg.add_define(f"USB_HOST_FIFO_PORT{port}_RX_LINES", rx)
        cg.add_define(f"USB_HOST_FIFO_PORT{port}_NPTX_LINES", nptx)
        cg.add_define(f"USB_HOST_FIFO_PORT{port}_PTX_LINES", ptx)
    if (split := fifo_split()) is None:
        return
    require_idf_version(
        FIFO_CUSTOM_MIN_IDF, f"Sizing the USB FIFO on the {get_esp32_variant()}"
    )(None)
    rx, nptx, ptx = split
    cg.add_define("USE_USB_HOST_FIFO_CONFIG")
    cg.add_define("USB_HOST_FIFO_RX_LINES", rx)
    cg.add_define("USB_HOST_FIFO_NPTX_LINES", nptx)
    cg.add_define("USB_HOST_FIFO_PTX_LINES", ptx)


def _set_max_packet_size(config: dict) -> dict:
    _get_data().max_packet_size = config[CONF_MAX_PACKET_SIZE]
    return config


def _validate_jtag_port(value: bool) -> bool:
    if not value:
        return value
    only_on_variant(supported=VARIANT_ESP32P4, msg_prefix=CONF_JTAG_PORT)(value)
    # usb_host_config_t.peripheral_map arrives in 5.5.1
    return require_idf_version(cv.Version(5, 5, 1), CONF_JTAG_PORT)(value)


def _validate_dual_port(value: bool) -> bool:
    if not value:
        return value
    only_on_variant(supported=VARIANT_ESP32P4, msg_prefix=CONF_DUAL_PORT)(value)
    # The USB Host Library in ESP-IDF 5.5 installs one controller only; espressif/usb (IDF 6.0) runs both
    return require_idf_version(cv.Version(6, 0, 0), CONF_DUAL_PORT)(value)


def _validate_ports(config: ConfigType) -> ConfigType:
    # full_speed_only sets up the high-speed controller, which jtag_port alone leaves unused
    if (
        config[CONF_JTAG_PORT]
        and not config[CONF_DUAL_PORT]
        and config.get(CONF_FULL_SPEED_ONLY)
    ):
        raise cv.Invalid(
            f"'{CONF_FULL_SPEED_ONLY}' applies to the high-speed port, not to '{CONF_JTAG_PORT}'; "
            f"add '{CONF_DUAL_PORT}: true' to run both ports"
        )
    # The FIFO is sized for the controller jtag_port selects, or for each controller with dual_port
    data = _get_data()
    data.jtag_port = config[CONF_JTAG_PORT]
    data.dual_port = config[CONF_DUAL_PORT]
    return config


def get_max_packet_size() -> int:
    return _get_data().max_packet_size


def uses_jtag_port() -> bool:
    """Whether usb_host drives the ESP32-P4's full-speed controller on the USB JTAG pins."""
    return _get_data().jtag_port


CONFIG_SCHEMA = cv.All(
    cv.COMPONENT_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(USBHost),
            cv.Optional(CONF_ENABLE_HUBS, default=False): cv.boolean,
            cv.Optional(CONF_MAX_TRANSFER_REQUESTS, default=16): cv.int_range(
                min=1, max=32
            ),
            cv.Optional(CONF_MAX_PACKET_SIZE, default=64): cv.one_of(
                64, 128, 256, 512, 1024, int=True
            ),
            cv.Optional(CONF_DEVICES): cv.ensure_list(usb_device_schema()),
            # The high-speed port as a full/low-speed host: full and low speed devices behind a
            # USB 2.0 hub need split transactions, which the ESP-IDF host stack does not do
            cv.Optional(CONF_FULL_SPEED_ONLY): cv.All(
                only_on_variant(
                    supported=VARIANT_ESP32P4, msg_prefix=CONF_FULL_SPEED_ONLY
                ),
                # The P4 HAL has usb_dwc_ll_hcfg_set_fsls_supp_only() from 5.3.3
                require_idf_version(cv.Version(5, 3, 3), CONF_FULL_SPEED_ONLY),
                cv.boolean,
            ),
            # ESP32-P4: host on the full-speed controller, through the pins of the USB JTAG unit (GPIO24/25)
            cv.Optional(CONF_JTAG_PORT, default=False): cv.All(
                cv.boolean, _validate_jtag_port
            ),
            # ESP32-P4: host on both controllers, the high-speed one and the full-speed one (GPIO26/27, or
            # GPIO24/25 with jtag_port)
            cv.Optional(CONF_DUAL_PORT, default=False): cv.All(
                cv.boolean, _validate_dual_port
            ),
        }
    ),
    only_on_variant(
        supported=[
            VARIANT_ESP32H4,
            VARIANT_ESP32P4,
            VARIANT_ESP32S2,
            VARIANT_ESP32S3,
            VARIANT_ESP32S31,
        ]
    ),
    _validate_ports,
    _set_max_packet_size,
)


async def register_usb_client(config: ConfigType) -> MockObj:
    var = await cg.new_component(config, config[CONF_VID], config[CONF_PID])
    # UTF-16 literals, the encoding the descriptors use, so the device compares code units
    if (manufacturer := config.get(CONF_MANUFACTURER)) is not None:
        cg.add(
            var.set_manufacturer_filter(
                cg.RawExpression(cpp_u16string_escape(manufacturer))
            )
        )
    if (product := config.get(CONF_PRODUCT)) is not None:
        cg.add(var.set_product_filter(cg.RawExpression(cpp_u16string_escape(product))))
    if (interface := config.get(CONF_INTERFACE_DESCRIPTION)) is not None:
        cg.add(
            var.set_interface_filter(cg.RawExpression(cpp_u16string_escape(interface)))
        )
    return var


async def to_code(config: ConfigType) -> None:
    # IDF 6.0 moved USB host to an external component
    if idf_version() >= cv.Version(6, 0, 0):
        add_idf_component(name="espressif/usb", ref="1.7.0")
    _set_control_transfer_size()
    if config.get(CONF_ENABLE_HUBS):
        add_idf_sdkconfig_option("CONFIG_USB_HOST_HUBS_SUPPORTED", True)
        # The USB driver in ESP-IDF 5.x resets a hub port once and starts its 30 ms wait when it sends
        # the reset request, not when the reset ends. A device that is not ready fails its first
        # request and is never enumerated (espressif/esp-usb#687; seen with the second hub chip
        # inside a 7-port Genesys Logic hub, 05E3:0610, which works with 50 ms or more).
        # espressif/usb 1.7.0 (IDF 6) starts the wait when the reset ends.
        set_idf_sdkconfig_default(
            "CONFIG_USB_HOST_EXT_PORT_RESET_RECOVERY_DELAY_MS", 100
        )
    if config.get(CONF_FULL_SPEED_ONLY):
        cg.add_define("USE_USB_HOST_FULL_SPEED_ONLY")
        # The wrappers are in libsrc.a, which the linker scans before the IDF libraries
        cg.add_build_flag("-Wl,--wrap=hcd_port_command")
        cg.add_build_flag("-Wl,--undefined=__wrap_hcd_port_command")

    cg.add_define("USB_HOST_MAX_REQUESTS", config[CONF_MAX_TRANSFER_REQUESTS])
    cg.add_define("USB_HOST_MAX_PACKET_SIZE", config[CONF_MAX_PACKET_SIZE])
    if config[CONF_JTAG_PORT]:
        cg.add_define("USE_USB_HOST_JTAG_PORT")
    if config[CONF_DUAL_PORT]:
        cg.add_define("USE_USB_HOST_DUAL_PORT")

    await cg.new_component(config)
    for device in config.get(CONF_DEVICES) or ():
        await register_usb_client(device)
