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
    CONF_NUMBER,
)
from esphome.core import CORE, ID
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

from . import registers

DOMAIN = "cmt2300a"
MULTI_CONF = True
CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["spi"]

CONF_CMT2300A_ID = "cmt2300a_id"
CONF_CRYSTAL_TOLERANCE = "crystal_tolerance"
CONF_FIFO_CS_PIN = "fifo_cs_pin"
CONF_GPIO2_PIN = "gpio2_pin"
CONF_GPIO3_PIN = "gpio3_pin"
CONF_WHITENING = "whitening"

# The radio's 64 byte FIFO also holds the length byte
MAX_PACKET_SIZE = 63

DATA_RATE = "1MHz"
MAX_DATA_RATE = 5e6

cmt2300a_ns = cg.esphome_ns.namespace("cmt2300a")
CMT2300A = cmt2300a_ns.class_("CMT2300A", cg.Component)
CMT2300AListener = cmt2300a_ns.class_("CMT2300AListener")

# One per platform that takes packets from a radio, keyed by the radio id; external components that call
# register_listener() must call request_listener_slot(radio_id) from their to_code too
request_listener_slot = cg.slot_counter("CMT2300A_LISTENER_COUNT")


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


def _validate_interrupt_pin(config: ConfigType) -> None:
    key = CONF_GPIO2_PIN if CONF_GPIO2_PIN in config else CONF_GPIO3_PIN
    # The interrupt wakes the loop when a packet has arrived
    if CORE.is_esp8266 and config[key][CONF_NUMBER] == 16:
        raise cv.Invalid(
            "GPIO16 has no interrupt, which the radio needs on this pin", path=[key]
        )


def _validate_modulation(config: ConfigType) -> None:
    bitrate = config[CONF_BITRATE]
    deviation = config[CONF_DEVIATION]
    low = bitrate * registers.MIN_DEVIATION_TO_BITRATE
    high = min(
        bitrate * registers.MAX_DEVIATION_TO_BITRATE,
        registers.MAX_HALF_WIDTH - bitrate / 2,
    )
    if not low <= deviation <= high:
        raise cv.Invalid(
            f"With this '{CONF_BITRATE}' the deviation must be {low:.0f} to {high:.0f} Hz",
            path=[CONF_DEVIATION],
        )


def _validate_power(config: ConfigType) -> None:
    if (power := config.get(CONF_PA_POWER)) is None:
        return
    known = registers.output_powers(config[CONF_FREQUENCY])
    if not known:
        raise cv.Invalid(
            "The radio can only receive on this frequency, as its power settings are not known",
            path=[CONF_PA_POWER],
        )
    if power not in known:
        raise cv.Invalid(
            f"On this frequency the power must be one of {', '.join(map(str, known))} dBm",
            path=[CONF_PA_POWER],
        )
    # The driver waits TRANSMIT_TIMEOUT_MS for a packet to be sent
    size = config[CONF_PAYLOAD_LENGTH] or MAX_PACKET_SIZE
    limit = TRANSMIT_TIMEOUT_MS / MARGIN
    if (airtime := packet_airtime_ms(airtime_settings(config), size)) > limit:
        raise cv.Invalid(
            f"With this '{CONF_BITRATE}' and '{CONF_PREAMBLE_SIZE}' a packet of {size} bytes takes "
            f"{airtime:.0f} ms to send, and the limit is {limit:.0f} ms",
            path=[CONF_PREAMBLE_SIZE],
        )


def validate_config(config: ConfigType) -> ConfigType:
    if registers.find_band(config[CONF_FREQUENCY]) is None:
        bands = ", ".join(
            f"{band.low / 1e6:g} to {band.high / 1e6:g} MHz" for band in registers.BANDS
        )
        raise cv.Invalid(f"The radio only covers {bands}", path=[CONF_FREQUENCY])
    if config[CONF_DATA_RATE] > MAX_DATA_RATE:
        raise cv.Invalid(
            "The radio takes at most 5 MHz on its SPI bus", path=[CONF_DATA_RATE]
        )
    _validate_interrupt_pin(config)
    _validate_modulation(config)
    _validate_power(config)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CMT2300A),
            cv.Optional(CONF_BITRATE, default=4800): cv.int_range(
                min=registers.MIN_BITRATE, max=registers.MAX_BITRATE
            ),
            cv.Optional(CONF_CRC_ENABLE, default=False): cv.boolean,
            # Of each of the two devices
            cv.Optional(CONF_CRYSTAL_TOLERANCE, default="20ppm"): cv.All(
                cv.float_with_unit("tolerance", "ppm"),
                cv.float_range(
                    min=registers.MIN_TOLERANCE_PPM / 2,
                    max=registers.MAX_TOLERANCE_PPM / 2,
                ),
            ),
            cv.Optional(CONF_DEVIATION, default="5kHz"): cv.All(
                cv.frequency,
                cv.int_range(min=registers.MIN_DEVIATION, max=registers.MAX_DEVIATION),
            ),
            cv.Required(CONF_FIFO_CS_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_FREQUENCY): cv.All(
                cv.frequency, cv.int_range(min=int(126.33e6), max=int(1020e6))
            ),
            cv.Optional(CONF_GPIO2_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_GPIO3_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_ON_PACKET): automation.validate_automation(single=True),
            cv.Optional(CONF_PA_POWER): cv.All(cv.decibel, cv.int_),
            cv.Optional(CONF_PAYLOAD_LENGTH, default=0): cv.int_range(
                min=0, max=MAX_PACKET_SIZE
            ),
            cv.Optional(CONF_PREAMBLE_SIZE, default=4): cv.int_range(min=1, max=0xFFFF),
            cv.Optional(CONF_RX_START, default=True): cv.boolean,
            cv.Required(CONF_SYNC_VALUE): cv.All(
                cv.ensure_list(cv.hex_uint8_t), cv.Length(min=1, max=8)
            ),
            cv.Optional(CONF_WHITENING, default=False): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(default_data_rate=DATA_RATE)),
    cv.has_exactly_one_key(CONF_GPIO2_PIN, CONF_GPIO3_PIN),
    validate_config,
)

# The radio also answers on the line that carries its commands
FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    DOMAIN, require_mosi=True, require_miso=False, three_wire=True
)


async def to_code(config: ConfigType) -> None:
    frequency = config[CONF_FREQUENCY]
    power = config.get(CONF_PA_POWER)
    values = registers.config_registers(
        frequency=frequency,
        bitrate=config[CONF_BITRATE],
        deviation=config[CONF_DEVIATION],
        tolerance_ppm=2 * config[CONF_CRYSTAL_TOLERANCE],
        preamble_size=config[CONF_PREAMBLE_SIZE],
        sync_value=config[CONF_SYNC_VALUE],
        payload_length=config[CONF_PAYLOAD_LENGTH],
        max_payload_length=MAX_PACKET_SIZE,
        crc=config[CONF_CRC_ENABLE],
        whitening=config[CONF_WHITENING],
        power=None if power is None else registers.output_powers(frequency)[power],
    )
    table = cg.progmem_array(
        ID(f"{config[CONF_ID]}_registers", is_declaration=True, type=cg.uint8),
        list(values),
    )
    interrupt_pin = await cg.gpio_pin_expression(
        config.get(CONF_GPIO2_PIN) or config[CONF_GPIO3_PIN]
    )
    var = await cg.new_component(config, table, interrupt_pin)
    for device, cs_pin in (
        (var.get_register_device(), CONF_CS_PIN),
        (var.get_fifo_device(), CONF_FIFO_CS_PIN),
    ):
        await spi.register_spi_device(
            device, {**config, CONF_CS_PIN: config[cs_pin]}, three_wire=True
        )
    cg.add(var.set_settings(frequency, config[CONF_BITRATE], config[CONF_DEVIATION]))
    cg.add(var.set_payload_length(config[CONF_PAYLOAD_LENGTH]))
    cg.add(var.set_crc_enable(config[CONF_CRC_ENABLE]))
    cg.add(var.set_rx_start(config[CONF_RX_START]))
    cg.add_optional(var.set_pa_power, power)
    if (on_packet := config.get(CONF_ON_PACKET)) is not None:
        await automation.build_callback_automation(
            var,
            "add_on_packet_callback",
            [(cg.ByteView, "x"), (cg.float_, "rssi"), (cg.float_, "snr")],
            on_packet,
        )


NO_ARGS_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(CMT2300A),
    }
)


for _name, _call in (
    ("cmt2300a.set_mode_rx", "set_mode_rx()"),
    ("cmt2300a.set_mode_sleep", "set_mode_sleep()"),
    ("cmt2300a.set_mode_standby", "set_mode_standby()"),
):
    automation.register_apply_action(
        _name, NO_ARGS_ACTION_SCHEMA, automation.ApplyCall(_call)
    )


SEND_PACKET_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(CMT2300A),
        cv.Required(CONF_DATA): cv.templatable(validate_packet_data),
    },
    key=CONF_DATA,
)


automation.register_apply_action(
    "cmt2300a.send_packet",
    SEND_PACKET_ACTION_SCHEMA,
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})", stack=MAX_PACKET_SIZE),
)
