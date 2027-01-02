from dataclasses import dataclass, field
import logging
from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.const import (
    CONF_BITRATE,
    CONF_CRC_ENABLE,
    CONF_DEVIATION,
    CONF_ON_PACKET,
    CONF_PA_POWER,
    CONF_PAYLOAD_LENGTH,
    CONF_PREAMBLE_SIZE,
    CONF_RX_START,
    CONF_SYNC_VALUE,
)
from esphome.components.packet_interface.radio_link import (
    MARGIN,
    TRANSMIT_TIMEOUT_MS,
    packet_airtime_ms,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_CS_PIN,
    CONF_DATA,
    CONF_DATA_RATE,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_INVERTED,
    CONF_IRQ_PIN,
    CONF_NUMBER,
)
from esphome.core import CORE, ID, Lambda, core_data_accessor
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

from . import registers
from .registers import MAX_PACKET_SIZE, MAX_SYNC_SIZE

_LOGGER = logging.getLogger(__name__)

DOMAIN = "cmt2300a"
MULTI_CONF = True
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["spi"]

CONF_CRYSTAL_TOLERANCE = "crystal_tolerance"
CONF_FIFO_CS_PIN = "fifo_cs_pin"
CONF_WHITENING = "whitening"

# The driver waits TRANSMIT_TIMEOUT_MS for a packet to be sent
MAX_AIRTIME_MS = TRANSMIT_TIMEOUT_MS / MARGIN

DEFAULT_PA_POWER = 10

cmt2300a_ns = cg.esphome_ns.namespace("cmt2300a")
CMT2300A = cmt2300a_ns.class_("CMT2300A", cg.Component)


@dataclass
class CMT2300AData:
    # The radio of each send_packet action and the size of its data, None if only known when it runs.
    # An omitted id is resolved in place by the ID pass.
    senders: list[tuple[ID, int | None]] = field(default_factory=list)


_get_data = core_data_accessor(DOMAIN, CMT2300AData)
_request_packet_callback_slot = cg.slot_counter("CMT2300A_PACKET_CALLBACK_COUNT")


def _note_sender(config: ConfigType) -> ConfigType:
    """Record a send_packet action, which final validation checks against the settings of its radio."""
    data = config[CONF_DATA]
    size = None if isinstance(data, Lambda) else len(data)
    _get_data().senders.append((config[CONF_ID], size))
    return config


@schema_extractor("schema")
def validate_raw_data(value: Any) -> bytes | list[int]:
    if value is SCHEMA_EXTRACT:
        return cv.ensure_list(cv.hex_uint8_t)
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, list):
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        "data must either be a string wrapped in quotes or a list of bytes"
    )


validate_packet_data = cv.All(validate_raw_data, cv.Length(min=1, max=MAX_PACKET_SIZE))


def airtime_settings(config: ConfigType) -> ConfigType:
    """The settings under the names packet_airtime_ms() reads."""
    return {**config, "modulation": "FSK"}


def _validate_irq_pin(pin: ConfigType) -> ConfigType:
    """The interrupt wakes the loop when a packet has arrived."""
    if CORE.is_esp8266 and pin[CONF_NUMBER] == 16:
        raise cv.Invalid("GPIO16 has no interrupt, which the radio needs on this pin")
    if pin[CONF_INVERTED]:
        raise cv.Invalid(
            "The radio sets the level of this pin, so it cannot be inverted"
        )
    return pin


def _validate_band(frequency: int) -> int:
    if registers.find_band(frequency) is None:
        bands = ", ".join(
            f"{band.low / 1e6:g} to {band.high / 1e6:g} MHz" for band in registers.BANDS
        )
        raise cv.Invalid(f"The radio only covers {bands}")
    return frequency


def _validate_modulation(config: ConfigType) -> ConfigType:
    bitrate = config[CONF_BITRATE]
    deviation = config[CONF_DEVIATION]
    low, high = registers.deviation_range(bitrate)
    if not low <= deviation <= high:
        raise cv.Invalid(
            f"With this '{CONF_BITRATE}' the deviation must be {low:.0f} to {high:.0f} Hz",
            path=[CONF_DEVIATION],
        )
    frequency = config[CONF_FREQUENCY]
    offset = registers.largest_offset(frequency, config[CONF_CRYSTAL_TOLERANCE])
    if (
        registers.filter_half_width(bitrate, deviation, offset)
        > registers.MAX_HALF_WIDTH
    ):
        raise cv.Invalid(
            f"The signal is wider than the receiver; reduce this, '{CONF_BITRATE}' or '{CONF_DEVIATION}'",
            path=[CONF_CRYSTAL_TOLERANCE],
        )
    # Half the offset, as the crystals of two devices are rarely both at their limit and in opposite directions
    if (room := registers.tracking_room(frequency)) < offset / 2:
        _LOGGER.warning(
            "On %.3f MHz the receiver can only follow devices that are at most %.1f kHz off. "
            "If packets are missed, use another frequency",
            frequency / 1e6,
            room / 1e3,
        )
    return config


def _validate_power(config: ConfigType) -> ConfigType:
    """Check the power or add the default one; settings that cannot send get none, so the radio only receives."""
    known = registers.output_powers(config[CONF_FREQUENCY])
    airtime = packet_airtime_ms(
        airtime_settings(config), config[CONF_PAYLOAD_LENGTH] or MAX_PACKET_SIZE
    )
    if (power := config.get(CONF_PA_POWER)) is None:
        if DEFAULT_PA_POWER in known and airtime <= MAX_AIRTIME_MS:
            return {**config, CONF_PA_POWER: DEFAULT_PA_POWER}
        return config
    if not known:
        raise cv.Invalid(
            "The radio can only receive on this frequency, as its power settings are not known; leave this out",
            path=[CONF_PA_POWER],
        )
    if power not in known:
        raise cv.Invalid(
            f"On this frequency the power must be one of {', '.join(map(str, known))} dBm",
            path=[CONF_PA_POWER],
        )
    if airtime > MAX_AIRTIME_MS:
        raise cv.Invalid(
            f"The longest packet takes {airtime:.0f} ms to send, and the limit is {MAX_AIRTIME_MS:.0f} ms; "
            f"reduce this or raise '{CONF_BITRATE}'",
            path=[CONF_PREAMBLE_SIZE],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CMT2300A),
            cv.Optional(CONF_BITRATE, default=4800): cv.int_range(
                min=registers.MIN_BITRATE, max=registers.MAX_BITRATE
            ),
            cv.Optional(CONF_CRC_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_CRYSTAL_TOLERANCE, default="20ppm"): cv.All(
                cv.float_with_unit("tolerance", "ppm"),
                cv.float_range(
                    min=registers.MIN_TOLERANCE_PPM, max=registers.MAX_TOLERANCE_PPM
                ),
            ),
            cv.Optional(CONF_DEVIATION, default="5kHz"): cv.All(cv.frequency, cv.int_),
            cv.Required(CONF_FIFO_CS_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_FREQUENCY): cv.All(cv.frequency, cv.int_, _validate_band),
            # The radio's GPIO2 or GPIO3, which report the same events
            cv.Required(CONF_IRQ_PIN): cv.All(
                pins.internal_gpio_input_pin_schema, _validate_irq_pin
            ),
            cv.Optional(CONF_ON_PACKET): automation.validate_synchronous_automation(
                "on_packet", "the packet", single=True
            ),
            cv.Optional(CONF_PA_POWER): cv.All(cv.decibel, cv.int_),
            cv.Optional(CONF_PAYLOAD_LENGTH, default=0): cv.int_range(
                min=0, max=MAX_PACKET_SIZE
            ),
            cv.Optional(CONF_PREAMBLE_SIZE, default=4): cv.int_range(min=1, max=0xFFFF),
            cv.Optional(CONF_RX_START, default=True): cv.boolean,
            cv.Required(CONF_SYNC_VALUE): cv.All(
                cv.ensure_list(cv.hex_uint8_t), cv.Length(min=1, max=MAX_SYNC_SIZE)
            ),
            cv.Optional(CONF_WHITENING, default=False): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema())
    .extend(
        {
            cv.Optional(CONF_DATA_RATE, default="1MHz"): cv.All(
                spi.SPI_DATA_RATE_SCHEMA,
                cv.Range(max=5e6, msg="The radio takes at most 5 MHz on its SPI bus"),
            ),
            cv.Optional(spi.CONF_SPI_MODE): cv.invalid(
                "The radio only has one SPI mode; leave this out"
            ),
        }
    ),
    _validate_modulation,
    _validate_power,
)


def _validate_senders(config: ConfigType) -> ConfigType:
    sizes = [size for radio, size in _get_data().senders if radio == config[CONF_ID]]
    if sizes and CONF_PA_POWER not in config:
        raise cv.Invalid(
            f"'cmt2300a.send_packet' needs '{CONF_PA_POWER}', which has no default with these radio settings"
        )
    if length := config[CONF_PAYLOAD_LENGTH]:
        for size in sizes:
            if size not in (None, length):
                raise cv.Invalid(
                    f"A 'cmt2300a.send_packet' has {size} bytes of data, but each packet must have {length}",
                    path=[CONF_PAYLOAD_LENGTH],
                )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    _validate_senders,
    # The radio also answers on the line that carries its commands
    spi.final_validate_device_schema(
        DOMAIN, require_mosi=True, require_miso=False, three_wire=True
    ),
)


async def to_code(config: ConfigType) -> None:
    frequency = config[CONF_FREQUENCY]
    power = config.get(CONF_PA_POWER)
    values = registers.config_registers(
        frequency=frequency,
        bitrate=config[CONF_BITRATE],
        deviation=config[CONF_DEVIATION],
        tolerance_ppm=config[CONF_CRYSTAL_TOLERANCE],
        preamble_size=config[CONF_PREAMBLE_SIZE],
        sync_value=config[CONF_SYNC_VALUE],
        payload_length=config[CONF_PAYLOAD_LENGTH],
        crc=config[CONF_CRC_ENABLE],
        whitening=config[CONF_WHITENING],
        power=power,
    )
    table = cg.shared_progmem_array("cmt2300a_registers", cg.uint8, list(values))
    irq_pin = await cg.gpio_pin_expression(config[CONF_IRQ_PIN])
    var = await cg.new_component(config, table, irq_pin)
    fifo_config = {**config, CONF_CS_PIN: config[CONF_FIFO_CS_PIN]}
    await spi.register_spi_device(var.get_register_device(), config, three_wire=True)
    await spi.register_spi_device(var.get_fifo_device(), fifo_config, three_wire=True)
    cg.add(var.set_settings(frequency, config[CONF_BITRATE], config[CONF_DEVIATION]))
    if payload_length := config[CONF_PAYLOAD_LENGTH]:
        cg.add(var.set_payload_length(payload_length))
    if config[CONF_CRC_ENABLE]:
        cg.add(var.set_crc_enable(True))
    if not config[CONF_RX_START]:
        cg.add(var.set_rx_start(False))
    cg.add_optional(var.set_pa_power, power)
    if (on_packet := config.get(CONF_ON_PACKET)) is not None:
        _request_packet_callback_slot(str(var))
        await automation.build_callback_automation(
            var,
            "add_on_packet_callback",
            [(cg.ByteView, "x"), (cg.float_, "rssi"), (cg.float_, "snr")],
            on_packet,
        )


NO_ARGS_ACTION_SCHEMA = automation.maybe_simple_id(
    {cv.GenerateID(): cv.use_id(CMT2300A)}
)

for _mode in ("rx", "standby", "sleep"):
    automation.register_apply_action(
        f"cmt2300a.set_mode_{_mode}",
        NO_ARGS_ACTION_SCHEMA,
        automation.ApplyCall(f"set_mode_{_mode}()"),
    )


SEND_PACKET_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(CMT2300A),
        cv.Required(CONF_DATA): cv.templatable(validate_packet_data),
    },
    _note_sender,
    key=CONF_DATA,
)

automation.register_apply_action(
    "cmt2300a.send_packet",
    SEND_PACKET_ACTION_SCHEMA,
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})", stack=MAX_PACKET_SIZE),
)
