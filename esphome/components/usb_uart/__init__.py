from collections.abc import Callable

import esphome.codegen as cg
from esphome.components.const import CONF_DATA_BITS, CONF_PARITY, CONF_STOP_BITS
from esphome.components.esp32 import VARIANT_ESP32P4, get_esp32_variant
from esphome.components.uart import (
    CONF_DEBUG_PREFIX,
    CONF_FLUSH_TIMEOUT,
    UARTComponent,
    UARTParityOptions,
    mark_serial_adapter,
    mark_unclocked,
)
from esphome.components.usb_host import (
    CONF_INTERFACE_DESCRIPTION,
    CONF_MAX_TRANSFER_REQUESTS,
    get_max_packet_size,
    get_max_transfer_requests,
    register_usb_client,
    usb_device_schema,
)
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_BUFFER_SIZE,
    CONF_CHANNELS,
    CONF_DEBUG,
    CONF_DUMMY_RECEIVER,
    CONF_ID,
    CONF_TYPE,
)
from esphome.core import CORE, ID
from esphome.cpp_types import Component
from esphome.types import ConfigType

AUTO_LOAD = ["uart", "usb_host", "bytebuffer"]
CODEOWNERS = ["@clydebarrow"]
DOMAIN = "usb_uart"

usb_uart_ns = cg.esphome_ns.namespace("usb_uart")
USBUartComponent = usb_uart_ns.class_("USBUartComponent", Component)
USBUartChannel = usb_uart_ns.class_("USBUartChannel", UARTComponent)
CH934XChannel = usb_uart_ns.class_("CH934XChannel", UARTComponent)


def is_usb_uart_channel(uart_id: ID, full_config: ConfigType) -> bool:
    return any(
        channel[CONF_ID] == uart_id
        for device in full_config.get(DOMAIN) or []
        for channel in device[CONF_CHANNELS]
    )


UART_PARITY_OPTIONS = UARTParityOptions.options(
    "NONE", "EVEN", "ODD", "MARK", "SPACE", prefix="UART_CONFIG_PARITY_"
)

UARTStopBitsOptions = usb_uart_ns.enum("UARTStopBitsOptions")
UART_STOP_BITS_OPTIONS = UARTStopBitsOptions.options(
    "1", "1.5", "2", prefix="UART_CONFIG_STOP_BITS_"
)

DEFAULT_BAUD_RATE = 9600
CH934X_TX_HEADER_SIZE = 3
CONF_CLAIM_COMM_INTERFACE = "claim_comm_interface"


class Type:
    def __init__(
        self,
        name: str,
        vid: int,
        pid: int,
        cls: str | None,
        max_channels: int = 1,
        baud_rate_required: bool = True,
        channel_cls: cg.MockObjClass | None = None,
        max_baud: int = 1_000_000,
        has_comm_interface: bool = False,
        serial_line: bool = True,
        min_baud: int = 300,
        min_data_bits: int = 5,
        parities: tuple[str, ...] = tuple(UART_PARITY_OPTIONS),
        stop_bits: tuple[str, ...] = tuple(UART_STOP_BITS_OPTIONS),
    ) -> None:
        self.name = name
        cls = cls or name
        self.vid = vid
        self.pid = pid
        self.cls = usb_uart_ns.class_(f"USBUartType{cls}", USBUartComponent)
        # CDC ACM lives in usb_uart.cpp; each vendor driver has its own <cls>.cpp
        self.driver = None if cls == "CdcAcm" else cls
        self._max_channels = max_channels
        self.baud_rate_required = baud_rate_required
        self.channel_cls = channel_cls or USBUartChannel
        self.max_baud = max_baud
        # True for types that claim the CDC comm (interrupt) interface; only these
        # accept the claim_comm_interface option.
        self.has_comm_interface = has_comm_interface
        # False for a native USB endpoint, whose baud rate is nominal.
        self.serial_line = serial_line
        self.min_baud = min_baud
        self.min_data_bits = min_data_bits
        self.parities = {key: UART_PARITY_OPTIONS[key] for key in parities}
        self.stop_bits = {key: UART_STOP_BITS_OPTIONS[key] for key in stop_bits}

    # CDC-style devices use one bulk IN + one bulk OUT endpoint per channel.
    ENDPOINTS_PER_CHANNEL = 2
    # USB endpoints the host controller provides: 15 on the ESP32-P4, 7 elsewhere.
    ENDPOINTS_ESP32P4 = 15
    ENDPOINTS_DEFAULT = 7

    @property
    def max_channels(self) -> int:
        total_endpoints = (
            self.ENDPOINTS_ESP32P4
            if CORE.is_esp32 and get_esp32_variant() == VARIANT_ESP32P4
            else self.ENDPOINTS_DEFAULT
        )
        # One endpoint always stays reserved for enumeration, so it cannot carry a channel.
        return min(
            self._max_channels, (total_endpoints - 1) // self.ENDPOINTS_PER_CHANNEL
        )


class MpxType(Type):
    """A multiplexed device: every channel shares one bulk IN/OUT pair.

    CH934x parts carry all ports over a single data endpoint pair plus one command
    pair, so the device costs four endpoints no matter how many ports it exposes.
    The endpoint budget in Type.max_channels does not apply, which is why an
    8-port ch348 validates on variants with only 7 endpoints.
    """

    @property
    def max_channels(self) -> int:
        return self._max_channels


uart_types = (
    MpxType(
        "CH9344",
        0x1A86,
        0xE018,
        "CH934X",
        4,
        channel_cls=CH934XChannel,
        max_baud=12_000_000,
        stop_bits=("1", "2"),
    ),
    MpxType(
        "CH348",
        0x1A86,
        0x55D9,
        "CH934X",
        8,
        channel_cls=CH934XChannel,
        max_baud=6_000_000,
        min_baud=1200,
        min_data_bits=8,
        parities=("NONE", "EVEN", "ODD"),
        stop_bits=("1", "2"),
    ),
    Type(
        "CDC_ACM", 0, 0, "CdcAcm", 1, baud_rate_required=False, has_comm_interface=True
    ),
    Type("CH34X", 0x1A86, 0x55D5, "CH34X", 4, max_baud=2_000_000),
    Type("CH340", 0x1A86, 0x7523, "CH34X", 1, max_baud=2_000_000),
    Type("CP210X", 0x10C4, 0xEA60, "CP210X", 3, max_baud=2_000_000),
    Type(
        "ESP_JTAG",
        0x303A,
        0x1001,
        "CdcAcm",
        1,
        baud_rate_required=False,
        has_comm_interface=True,
        serial_line=False,
    ),
    Type("FT232", 0x0403, 0x6001, "FT23XX", 1, max_baud=3_000_000),
    Type("FT2232", 0x0403, 0x6010, "FT23XX", 2, max_baud=12_000_000),
    Type("FT4232", 0x0403, 0x6011, "FT23XX", 4, max_baud=12_000_000),
    Type("PL2303", 0x067B, 0x2303, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GB", 0x067B, 0x23B3, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GC", 0x067B, 0x23A3, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GE", 0x067B, 0x23E3, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GL", 0x067B, 0x23D3, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GS", 0x067B, 0x23F3, "PL2303", 1, max_baud=6_000_000),
    Type("PL2303GT", 0x067B, 0x23C3, "PL2303", 1, max_baud=6_000_000),
    Type(
        "STM32_VCP",
        0x0483,
        0x5740,
        "CdcAcm",
        1,
        baud_rate_required=False,
        has_comm_interface=True,
    ),
)

_TYPES_BY_NAME = {it.name: it for it in uart_types}


def _driver_define(driver: str) -> str:
    return f"USE_USB_UART_{driver}"


FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        f"{it.driver.lower()}.cpp": _driver_define(it.driver)
        for it in uart_types
        if it.driver is not None
    }
)


def _channel_limit(type_: Type) -> Callable[[list], list]:
    """Check the channel count against the type's limit, which depends on the target."""

    def validator(value: list) -> list:
        if len(value) > (limit := type_.max_channels):
            raise cv.Invalid(
                f"Device type {type_.name} supports a maximum of {limit} channels"
            )
        return value

    return validator


def channel_schema(type_: "Type") -> cv.Schema:
    schema = cv.Schema(
        {
            cv.Required(CONF_CHANNELS): cv.All(
                cv.ensure_list(
                    cv.Schema(
                        {
                            cv.GenerateID(): cv.All(
                                cv.declare_id(type_.channel_cls),
                                mark_serial_adapter
                                if type_.serial_line
                                else mark_unclocked,
                            ),
                            cv.Optional(CONF_BUFFER_SIZE, default=256): cv.int_range(
                                min=64, max=8192
                            ),
                            (
                                cv.Required(CONF_BAUD_RATE)
                                if type_.baud_rate_required
                                else cv.Optional(
                                    CONF_BAUD_RATE, default=DEFAULT_BAUD_RATE
                                )
                            ): cv.int_range(min=type_.min_baud, max=type_.max_baud),
                            cv.Optional(CONF_STOP_BITS, default="1"): cv.enum(
                                type_.stop_bits, upper=True
                            ),
                            cv.Optional(CONF_PARITY, default="NONE"): cv.enum(
                                type_.parities, upper=True
                            ),
                            cv.Optional(CONF_DATA_BITS, default=8): cv.int_range(
                                min=type_.min_data_bits, max=8
                            ),
                            cv.Optional(CONF_DUMMY_RECEIVER, default=False): cv.boolean,
                            cv.Optional(CONF_DEBUG, default=False): cv.boolean,
                            cv.Optional(CONF_DEBUG_PREFIX, default=""): cv.string,
                            cv.Optional(
                                CONF_FLUSH_TIMEOUT, default="100ms"
                            ): cv.positive_time_period_milliseconds,
                        }
                    )
                ),
                cv.Length(min=1, msg="At least one channel is required"),
                _channel_limit(type_),
            ),
        }
    )
    if type_.has_comm_interface:
        # The comm (interrupt) interface pins a host hardware channel per device;
        # disable to save one on channel-poor hosts (some devices may need it
        # claimed before enabling data flow).
        schema = schema.extend(
            {cv.Optional(CONF_CLAIM_COMM_INTERFACE, default=True): cv.boolean}
        )
    else:
        schema = schema.extend(
            {
                cv.Optional(CONF_CLAIM_COMM_INTERFACE): cv.invalid(
                    f"'{CONF_CLAIM_COMM_INTERFACE}' is only supported on device types "
                    f"that claim the CDC comm interface; {type_.name} never claims it"
                )
            }
        )
    return schema


def _validate_filtered_channels(config: ConfigType) -> ConfigType:
    # The filter binds a single interface, so only one port can be used
    if CONF_INTERFACE_DESCRIPTION in config and len(config[CONF_CHANNELS]) > 1:
        raise cv.Invalid(
            f"Only one channel is supported when '{CONF_INTERFACE_DESCRIPTION}' is set",
            path=[CONF_CHANNELS],
        )
    return config


CONFIG_SCHEMA = cv.ensure_list(
    cv.typed_schema(
        {
            it.name: cv.All(
                usb_device_schema(it.cls, it.vid, it.pid).extend(channel_schema(it)),
                _validate_filtered_channels,
            )
            for it in uart_types
        },
        upper=True,
    )
)


def _final_validate(config: list[ConfigType]) -> None:
    for index, device in enumerate(config):
        if not isinstance(_TYPES_BY_NAME[device[CONF_TYPE]], MpxType):
            continue
        # An output transfer for each channel, the data and command readers, and a spare, since
        # a reader submits its next transfer before the slot of the last one is freed
        needed = len(device[CONF_CHANNELS]) + 3
        if get_max_transfer_requests() < needed:
            raise cv.Invalid(
                f"{device[CONF_TYPE]} with {len(device[CONF_CHANNELS])} channels needs "
                f"usb_host {CONF_MAX_TRANSFER_REQUESTS} of at least {needed}",
                path=[index, CONF_CHANNELS],
            )


FINAL_VALIDATE_SCHEMA = _final_validate


_add_channel = cg.slot_list("USB_UART_CHANNEL_COUNT", "add_channel", DOMAIN)


async def to_code(config: list[ConfigType]) -> None:
    mps = get_max_packet_size()
    output_chunk_count = 3
    for device in config:
        buffer_size = max(
            channel[CONF_BUFFER_SIZE] for channel in device[CONF_CHANNELS]
        )
        if isinstance(_TYPES_BY_NAME[device[CONF_TYPE]], MpxType):
            # Part of each packet is the header, so round up
            need = -(-buffer_size // (mps - CH934X_TX_HEADER_SIZE)) + 1
        else:
            need = max(buffer_size // mps, 2) + 1
        output_chunk_count = max(output_chunk_count, need)
    cg.add_define("USB_UART_OUTPUT_CHUNK_COUNT", output_chunk_count)
    # Pinned to CH934XChannel::TX_HEADER_SIZE by a static_assert in usb_uart.h. The
    # default lives in esphome/core/defines.h so the assert also builds under the
    # checked-in defines used by CI clang-tidy.
    cg.add_define("USB_UART_CH934X_TX_HEADER_SIZE", CH934X_TX_HEADER_SIZE)

    for device in config:
        if (driver := _TYPES_BY_NAME[device[CONF_TYPE]].driver) is not None:
            cg.add_define(_driver_define(driver))
        var = await register_usb_client(device)
        # The C++ default is true; only emit the override
        if not device.get(CONF_CLAIM_COMM_INTERFACE, True):
            cg.add(var.set_claim_comm_interface(False))
        for index, channel in enumerate(device[CONF_CHANNELS]):
            chvar = cg.new_Pvariable(channel[CONF_ID], index, channel[CONF_BUFFER_SIZE])
            await cg.register_parented(chvar, var)
            cg.add(chvar.set_stop_bits(channel[CONF_STOP_BITS]))
            cg.add(chvar.set_data_bits(channel[CONF_DATA_BITS]))
            cg.add(chvar.set_parity(channel[CONF_PARITY]))
            cg.add(chvar.set_baud_rate(channel[CONF_BAUD_RATE]))
            cg.add(chvar.set_dummy_receiver(channel[CONF_DUMMY_RECEIVER]))
            cg.add(chvar.set_flush_timeout(channel[CONF_FLUSH_TIMEOUT]))
            cg.add(chvar.set_debug(channel[CONF_DEBUG]))
            if channel[CONF_DEBUG_PREFIX]:
                cg.add(chvar.set_debug_prefix(channel[CONF_DEBUG_PREFIX]))
            cg.add(_add_channel(var, chvar))
            if channel[CONF_DEBUG]:
                cg.add_define("USE_UART_DEBUGGER")
