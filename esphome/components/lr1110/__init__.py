import math
from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.const import (
    CONF_BANDWIDTH,
    CONF_CODING_RATE,
    CONF_CRC_ENABLE,
    CONF_ON_PACKET,
    CONF_PA_POWER,
    CONF_PREAMBLE_SIZE,
    CONF_RST_PIN,
    CONF_RX_START,
    CONF_SPREADING_FACTOR,
    CONF_TCXO_DELAY,
    CONF_TCXO_VOLTAGE,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUSY_PIN,
    CONF_DATA,
    CONF_FREQUENCY,
    CONF_IRQ_PIN,
    CONF_NUMBER,
)
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@venglin"]
DEPENDENCIES = ["spi"]
DOMAIN = "lr1110"
MULTI_CONF = True

CONF_GNSS = "gnss"
CONF_RF_SWITCH = "rf_switch"
CONF_RX = "rx"
CONF_RX_BOOSTED_GAIN = "rx_boosted_gain"
CONF_STANDBY = "standby"
CONF_SYNC_WORD = "sync_word"
CONF_TX = "tx"
CONF_TX_HP = "tx_hp"
CONF_WIFI_SCAN = "wifi_scan"

lr1110_ns = cg.esphome_ns.namespace("lr1110")
LR1110 = lr1110_ns.class_("LR1110", cg.Component, spi.SPIDevice)

MAX_PACKET_SIZE = 255
# In dBm; more needs the high power amplifier
LOW_POWER_PA_MAX = 14
# The radio counts 24 bits of 1/32768 s
MAX_TRANSMIT_TIMEOUT_STEPS = 0xFFFFFF

# Name: (register value, Hz)
BANDWIDTHS = {
    "62_5kHz": (0x03, 62500),
    "125_0kHz": (0x04, 125000),
    "250_0kHz": (0x05, 250000),
    "500_0kHz": (0x06, 500000),
}
CODING_RATES = {"CR_4_5": 1, "CR_4_6": 2, "CR_4_7": 3, "CR_4_8": 4}
TCXO_VOLTAGES = {
    "1_6V": 0,
    "1_7V": 1,
    "1_8V": 2,
    "2_2V": 3,
    "2_4V": 4,
    "2_7V": 5,
    "3_0V": 6,
    "3_3V": 7,
}
TCXO_NONE = "NONE"
RF_SWITCH_OUTPUTS = {"DIO5": 1, "DIO6": 2, "DIO7": 4, "DIO8": 8, "DIO10": 16}
RF_SWITCH_MODES = (
    CONF_STANDBY,
    CONF_RX,
    CONF_TX,
    CONF_TX_HP,
    CONF_GNSS,
    CONF_WIFI_SCAN,
)


def low_data_rate(spreading_factor: int, bandwidth: int) -> bool:
    """Symbols of 16 ms and longer need the low data rate setting on both ends."""
    return 2**spreading_factor / bandwidth >= 0.016


def airtime_ms(config: ConfigType, length: int) -> float:
    """Time on the air of a packet with an explicit header, from the LoRa modem formula."""
    sf = config[CONF_SPREADING_FACTOR]
    bandwidth = BANDWIDTHS[config[CONF_BANDWIDTH]][1]
    # SF5 and SF6 use a longer sync and no header rounding
    short = sf < 7
    bits = 8 * length + 16 * config[CONF_CRC_ENABLE] - 4 * sf + (20 if short else 28)
    per_block = 4 * (sf - 2 * low_data_rate(sf, bandwidth))
    blocks = math.ceil(max(bits, 0) / per_block)
    symbols = (
        config[CONF_PREAMBLE_SIZE]
        + (6.25 if short else 4.25)
        + 8
        + blocks * (CODING_RATES[config[CONF_CODING_RATE]] + 4)
    )
    return symbols * 2**sf / bandwidth * 1000


def transmit_timeout_steps(config: ConfigType) -> int:
    """A fifth more than the longest packet takes, in steps of 1/32768 s."""
    timeout_ms = math.ceil(airtime_ms(config, MAX_PACKET_SIZE) * 1.2) + 50
    return timeout_ms * 32768 // 1000


def validate_transmit_timeout(config: ConfigType) -> ConfigType:
    if transmit_timeout_steps(config) > MAX_TRANSMIT_TIMEOUT_STEPS:
        raise cv.Invalid(
            "Sending the longest packet would take longer than the radio allows; use a shorter preamble, "
            "a lower spreading factor or a higher bandwidth",
            path=[CONF_PREAMBLE_SIZE],
        )
    return config


def validate_irq_pin(config: ConfigType) -> ConfigType:
    """The interrupt wakes the loop when a packet has arrived."""
    if CORE.is_esp8266 and config[CONF_IRQ_PIN][CONF_NUMBER] == 16:
        raise cv.Invalid(
            "GPIO16 has no interrupt, which the radio needs on this pin",
            path=[CONF_IRQ_PIN],
        )
    return config


def validate_rf_switch(config: ConfigType) -> ConfigType:
    """The switch levels for receiving and sending must be given, even if all are low."""
    if (rf_switch := config.get(CONF_RF_SWITCH)) is None:
        return config
    if CONF_RX not in rf_switch:
        raise cv.Invalid(
            f"'{CONF_RX}' is required; use an empty list if all outputs are low",
            path=[CONF_RF_SWITCH],
        )
    mode = CONF_TX_HP if config[CONF_PA_POWER] > LOW_POWER_PA_MAX else CONF_TX
    if mode not in rf_switch:
        raise cv.Invalid(
            f"'{mode}' is required with a pa_power of {config[CONF_PA_POWER]} dBm; "
            "use an empty list if all outputs are low",
            path=[CONF_RF_SWITCH],
        )
    return config


def rf_switch_params(rf_switch: ConfigType) -> list[int]:
    """Parameters of the command that makes the radio's outputs an antenna switch.

    The outputs used, then their levels in each mode, one bit per output, lowest bit DIO5.
    """
    levels = [
        sum(RF_SWITCH_OUTPUTS[output] for output in set(rf_switch.get(mode, [])))
        for mode in RF_SWITCH_MODES
    ]
    used = sum(RF_SWITCH_OUTPUTS[o] for o in set().union(*rf_switch.values()))
    # The slot of the 2.4 GHz transmitter, which the LR1110 does not have
    return [used, *levels[:4], 0, *levels[4:]]


def validate_raw_data(value: Any) -> bytes | list[int]:
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, list):
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        "data must either be a string wrapped in quotes or a list of bytes"
    )


_OUTPUT_LIST = cv.ensure_list(cv.one_of(*RF_SWITCH_OUTPUTS, upper=True))

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LR1110),
            cv.Required(CONF_BUSY_PIN): pins.gpio_input_pin_schema,
            cv.Required(CONF_IRQ_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_RST_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_FREQUENCY): cv.All(
                cv.frequency, cv.int_range(min=int(150e6), max=int(960e6))
            ),
            cv.Optional(CONF_BANDWIDTH, default="125_0kHz"): cv.one_of(*BANDWIDTHS),
            cv.Optional(CONF_SPREADING_FACTOR, default=7): cv.int_range(min=5, max=12),
            cv.Optional(CONF_CODING_RATE, default="CR_4_5"): cv.one_of(
                *CODING_RATES, upper=True
            ),
            cv.Optional(CONF_PREAMBLE_SIZE, default=8): cv.int_range(min=6, max=65535),
            cv.Optional(CONF_CRC_ENABLE, default=True): cv.boolean,
            cv.Optional(CONF_SYNC_WORD, default=0x12): cv.hex_uint8_t,
            cv.Optional(CONF_PA_POWER, default=14): cv.int_range(min=-17, max=22),
            cv.Optional(CONF_RX_START, default=True): cv.boolean,
            cv.Optional(CONF_RX_BOOSTED_GAIN, default=False): cv.boolean,
            cv.Optional(CONF_TCXO_VOLTAGE, default=TCXO_NONE): cv.one_of(
                *TCXO_VOLTAGES, TCXO_NONE, upper=True
            ),
            cv.Optional(CONF_TCXO_DELAY, default="5ms"): cv.All(
                cv.positive_time_period_microseconds,
                cv.Range(
                    min=cv.TimePeriod(microseconds=31),
                    max=cv.TimePeriod(milliseconds=500),
                ),
            ),
            cv.Optional(CONF_RF_SWITCH): cv.Schema(
                {cv.Optional(mode): _OUTPUT_LIST for mode in RF_SWITCH_MODES}
            ),
        }
    )
    .extend({cv.Optional(CONF_ON_PACKET): automation.validate_automation(single=True)})
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(True, 8e6, "mode0"))
    .add_extra(validate_transmit_timeout)
    .add_extra(validate_rf_switch)
    .add_extra(validate_irq_pin)
)

FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    DOMAIN, require_miso=True, require_mosi=True
)


async def to_code(config: ConfigType) -> None:
    var = await spi.new_spi_component(config)
    await cg.add_pin(var.set_busy_pin, config[CONF_BUSY_PIN])
    await cg.add_pin(var.set_irq_pin, config[CONF_IRQ_PIN])
    await cg.add_pin(var.set_rst_pin, config[CONF_RST_PIN])

    sf = config[CONF_SPREADING_FACTOR]
    bandwidth, bandwidth_hz = BANDWIDTHS[config[CONF_BANDWIDTH]]
    cg.add(
        var.set_modulation(
            sf,
            bandwidth,
            CODING_RATES[config[CONF_CODING_RATE]],
            low_data_rate(sf, bandwidth_hz),
        )
    )
    cg.add(var.set_frequency(config[CONF_FREQUENCY]))
    cg.add(var.set_preamble_size(config[CONF_PREAMBLE_SIZE]))
    cg.add(var.set_crc_enable(config[CONF_CRC_ENABLE]))
    cg.add(var.set_sync_word(config[CONF_SYNC_WORD]))
    cg.add(var.set_pa_power(config[CONF_PA_POWER]))
    cg.add(var.set_rx_start(config[CONF_RX_START]))
    cg.add(var.set_rx_boosted_gain(config[CONF_RX_BOOSTED_GAIN]))
    cg.add(var.set_transmit_timeout(transmit_timeout_steps(config)))
    if (voltage := config[CONF_TCXO_VOLTAGE]) != TCXO_NONE:
        steps = config[CONF_TCXO_DELAY].total_microseconds * 32768 // 1000000
        cg.add(var.set_tcxo(TCXO_VOLTAGES[voltage], steps))
    if (rf_switch := config.get(CONF_RF_SWITCH)) is not None:
        cg.add(var.set_rf_switch(cg.ArrayInitializer(*rf_switch_params(rf_switch))))
    if (on_packet := config.get(CONF_ON_PACKET)) is not None:
        cg.add_define("USE_LR1110_PACKET_TRIGGER")
        args = [(cg.ByteView, "x"), (cg.float_, "rssi"), (cg.float_, "snr")]
        cg.add(
            var.set_on_packet(
                await automation.build_trigger_callback(args, on_packet, params=args)
            )
        )


NO_ARGS_ACTION_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(LR1110)})

for _mode in ("rx", "standby", "sleep"):
    automation.register_apply_action(
        f"lr1110.set_mode_{_mode}",
        NO_ARGS_ACTION_SCHEMA,
        automation.ApplyCall(f"set_mode_{_mode}()"),
    )

automation.register_apply_action(
    "lr1110.send_packet",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(LR1110),
            cv.Required(CONF_DATA): cv.templatable(
                cv.All(validate_raw_data, cv.Length(min=1, max=MAX_PACKET_SIZE))
            ),
        },
        key=CONF_DATA,
    ),
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})", stack=MAX_PACKET_SIZE),
)
