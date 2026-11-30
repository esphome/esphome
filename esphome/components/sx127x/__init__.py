from dataclasses import dataclass
from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.const import (
    CONF_BANDWIDTH,
    CONF_BITRATE,
    CONF_CRC_ENABLE,
    CONF_DEVIATION,
    CONF_MODULATION,
    CONF_ON_PACKET,
    CONF_PA_POWER,
    CONF_PA_RAMP,
    CONF_PACKET_MODE,
    CONF_PAYLOAD_LENGTH,
    CONF_PREAMBLE_SIZE,
    CONF_RST_PIN,
    CONF_RX_START,
    CONF_SHAPING,
    CONF_SYNC_VALUE,
)
import esphome.config_validation as cv
from esphome.const import CONF_DATA, CONF_FREQUENCY
from esphome.core import CORE
from esphome.types import ConfigType

DOMAIN = "sx127x"
MULTI_CONF = True
CODEOWNERS = ["@swoboda1337"]
DEPENDENCIES = ["spi"]

CONF_SX127X_ID = "sx127x_id"

CONF_AFC_BANDWIDTH = "afc_bandwidth"
CONF_AUTO_CAL = "auto_cal"
CONF_BITSYNC = "bitsync"
CONF_CODING_RATE = "coding_rate"
CONF_DIO0_PIN = "dio0_pin"
CONF_DIO1_PIN = "dio1_pin"
CONF_PA_PIN = "pa_pin"
CONF_PREAMBLE_DETECT = "preamble_detect"
CONF_PREAMBLE_ERRORS = "preamble_errors"
CONF_PREAMBLE_POLARITY = "preamble_polarity"
CONF_RX_FLOOR = "rx_floor"
CONF_SPREADING_FACTOR = "spreading_factor"

sx127x_ns = cg.esphome_ns.namespace("sx127x")
SX127x = sx127x_ns.class_("SX127x", cg.Component, spi.SPIDevice)
SX127xListener = sx127x_ns.class_("SX127xListener")
SX127xBw = sx127x_ns.enum("SX127xBw")
SX127xOpMode = sx127x_ns.enum("SX127xOpMode")
SX127xPaConfig = sx127x_ns.enum("SX127xPaConfig")
SX127xPaRamp = sx127x_ns.enum("SX127xPaRamp")
SX127xModemCfg1 = sx127x_ns.enum("SX127xModemCfg1")

BW = {
    "2_6kHz": SX127xBw.SX127X_BW_2_6,
    "3_1kHz": SX127xBw.SX127X_BW_3_1,
    "3_9kHz": SX127xBw.SX127X_BW_3_9,
    "5_2kHz": SX127xBw.SX127X_BW_5_2,
    "6_3kHz": SX127xBw.SX127X_BW_6_3,
    "7_8kHz": SX127xBw.SX127X_BW_7_8,
    "10_4kHz": SX127xBw.SX127X_BW_10_4,
    "12_5kHz": SX127xBw.SX127X_BW_12_5,
    "15_6kHz": SX127xBw.SX127X_BW_15_6,
    "20_8kHz": SX127xBw.SX127X_BW_20_8,
    "25_0kHz": SX127xBw.SX127X_BW_25_0,
    "31_3kHz": SX127xBw.SX127X_BW_31_3,
    "41_7kHz": SX127xBw.SX127X_BW_41_7,
    "50_0kHz": SX127xBw.SX127X_BW_50_0,
    "62_5kHz": SX127xBw.SX127X_BW_62_5,
    "83_3kHz": SX127xBw.SX127X_BW_83_3,
    "100_0kHz": SX127xBw.SX127X_BW_100_0,
    "125_0kHz": SX127xBw.SX127X_BW_125_0,
    "166_7kHz": SX127xBw.SX127X_BW_166_7,
    "200_0kHz": SX127xBw.SX127X_BW_200_0,
    "250_0kHz": SX127xBw.SX127X_BW_250_0,
    "500_0kHz": SX127xBw.SX127X_BW_500_0,
}

CODING_RATE = {
    "CR_4_5": SX127xModemCfg1.CODING_RATE_4_5,
    "CR_4_6": SX127xModemCfg1.CODING_RATE_4_6,
    "CR_4_7": SX127xModemCfg1.CODING_RATE_4_7,
    "CR_4_8": SX127xModemCfg1.CODING_RATE_4_8,
}

MOD = SX127xOpMode.options("LORA", "FSK", "OOK", prefix="MOD_")

PA_PIN = SX127xPaConfig.options("RFO", "BOOST", prefix="PA_PIN_")

RAMP = {
    "10us": SX127xPaRamp.PA_RAMP_10,
    "12us": SX127xPaRamp.PA_RAMP_12,
    "15us": SX127xPaRamp.PA_RAMP_15,
    "20us": SX127xPaRamp.PA_RAMP_20,
    "25us": SX127xPaRamp.PA_RAMP_25,
    "31us": SX127xPaRamp.PA_RAMP_31,
    "40us": SX127xPaRamp.PA_RAMP_40,
    "50us": SX127xPaRamp.PA_RAMP_50,
    "62us": SX127xPaRamp.PA_RAMP_62,
    "100us": SX127xPaRamp.PA_RAMP_100,
    "125us": SX127xPaRamp.PA_RAMP_125,
    "250us": SX127xPaRamp.PA_RAMP_250,
    "500us": SX127xPaRamp.PA_RAMP_500,
    "1000us": SX127xPaRamp.PA_RAMP_1000,
    "2000us": SX127xPaRamp.PA_RAMP_2000,
    "3400us": SX127xPaRamp.PA_RAMP_3400,
}

SHAPING = {
    "CUTOFF_BR_X_2": SX127xPaRamp.CUTOFF_BR_X_2,
    "CUTOFF_BR_X_1": SX127xPaRamp.CUTOFF_BR_X_1,
    "GAUSSIAN_BT_0_3": SX127xPaRamp.GAUSSIAN_BT_0_3,
    "GAUSSIAN_BT_0_5": SX127xPaRamp.GAUSSIAN_BT_0_5,
    "GAUSSIAN_BT_1_0": SX127xPaRamp.GAUSSIAN_BT_1_0,
    "NONE": SX127xPaRamp.SHAPING_NONE,
}


def validate_raw_data(value: Any) -> bytes | list[int]:
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, list):
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        "data must either be a string wrapped in quotes or a list of bytes"
    )


MAX_PACKET_SIZE = 255
FIFO_SIZE = 64
MAX_LONG_PACKET_LENGTH = 1024
# The radio's payload length register is 8 bits, and empty packets are rejected.
validate_packet_data = cv.All(validate_raw_data, cv.Length(min=1, max=MAX_PACKET_SIZE))


def is_long_packet(config: ConfigType) -> bool:
    """Whether config uses long packet RX (payload_length above FIFO_SIZE or lambda)."""
    if config[CONF_MODULATION] == "LORA" or not config.get(CONF_PACKET_MODE):
        return False
    payload_length = config[CONF_PAYLOAD_LENGTH]
    return cg.is_template(payload_length) or payload_length > FIFO_SIZE


def long_packet_size(config: ConfigType) -> int:
    """The largest packet a long packet config receives."""
    payload_length = config[CONF_PAYLOAD_LENGTH]
    return MAX_LONG_PACKET_LENGTH if cg.is_template(payload_length) else payload_length


def validate_config(config: ConfigType) -> ConfigType:
    payload_length_is_lambda = cg.is_template(config[CONF_PAYLOAD_LENGTH])
    if config[CONF_MODULATION] == "LORA":
        bws = [
            "7_8kHz",
            "10_4kHz",
            "15_6kHz",
            "20_8kHz",
            "31_3kHz",
            "41_7kHz",
            "62_5kHz",
            "125_0kHz",
            "250_0kHz",
            "500_0kHz",
        ]
        if config[CONF_BANDWIDTH] not in bws:
            raise cv.Invalid(f"{config[CONF_BANDWIDTH]} is not available with LORA")
        if CONF_DIO0_PIN not in config:
            raise cv.Invalid("Cannot use LoRa without dio0_pin")
        if config[CONF_PREAMBLE_SIZE] < 6:
            raise cv.Invalid("Minimum 'preamble_size' is 6 with LORA")
        if payload_length_is_lambda:
            raise cv.Invalid("payload_length as a lambda is not available with LORA")
        if config[CONF_SPREADING_FACTOR] == 6 and config[CONF_PAYLOAD_LENGTH] == 0:
            raise cv.Invalid("Payload length must be set when spreading factor is 6")
        if config[CONF_PAYLOAD_LENGTH] > MAX_PACKET_SIZE:
            raise cv.Invalid(f"Payload length must be <= {MAX_PACKET_SIZE} with LORA")
        if CONF_DIO1_PIN in config:
            raise cv.Invalid("dio1_pin is not available with LORA")
    else:
        if config[CONF_BANDWIDTH] == "500_0kHz":
            raise cv.Invalid(f"{config[CONF_BANDWIDTH]} is only available with LORA")
        if config.get(CONF_AFC_BANDWIDTH) == "500_0kHz":
            raise cv.Invalid(
                "500_0kHz is only available with LORA", path=[CONF_AFC_BANDWIDTH]
            )
        if CONF_BITSYNC not in config:
            raise cv.Invalid("Config 'bitsync' required with FSK/OOK")
        if CONF_PACKET_MODE not in config:
            raise cv.Invalid("Config 'packet_mode' required with FSK/OOK")
        long_packet = is_long_packet(config)
        if config[CONF_PACKET_MODE] and not long_packet and CONF_DIO0_PIN not in config:
            raise cv.Invalid("Config 'dio0_pin' required in packet mode")
        if not config[CONF_PACKET_MODE] and (
            payload_length_is_lambda or config[CONF_PAYLOAD_LENGTH] > FIFO_SIZE
        ):
            raise cv.Invalid(
                f"packet_mode is required when payload_length > {FIFO_SIZE} or is a lambda"
            )
        if long_packet and CONF_DIO1_PIN not in config:
            raise cv.Invalid(
                f"dio1_pin is required when payload_length > {FIFO_SIZE} or is a lambda"
            )
        if long_packet and config[CONF_CRC_ENABLE]:
            raise cv.Invalid(
                f"crc_enable is not available with payload_length > {FIFO_SIZE}"
                " or a lambda"
            )
        if not long_packet and CONF_DIO1_PIN in config:
            raise cv.Invalid(
                "dio1_pin is only used in packet mode with payload_length >"
                f" {FIFO_SIZE} or a lambda"
            )
    if CONF_AFC_BANDWIDTH in config and config[CONF_MODULATION] != "FSK":
        raise cv.Invalid(
            "Config 'afc_bandwidth' only available with FSK", path=[CONF_AFC_BANDWIDTH]
        )
    if config[CONF_PA_PIN] == "RFO" and config[CONF_PA_POWER] > 15:
        raise cv.Invalid("PA power must be <= 15 dbm when using the RFO pin")
    if config[CONF_PA_PIN] == "BOOST" and config[CONF_PA_POWER] < 2:
        raise cv.Invalid("PA power must be >= 2 dbm when using the BOOST pin")
    return config


validate_frequency = cv.All(cv.frequency, cv.int_range(min=int(137e6), max=int(1020e6)))


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SX127x),
            cv.Optional(CONF_AFC_BANDWIDTH): cv.enum(BW),
            cv.Optional(CONF_AUTO_CAL, default=True): cv.boolean,
            cv.Optional(CONF_BANDWIDTH, default="125_0kHz"): cv.enum(BW),
            cv.Optional(CONF_BITRATE, default=4800): cv.int_range(min=500, max=300000),
            cv.Optional(CONF_BITSYNC): cv.boolean,
            cv.Optional(CONF_CODING_RATE, default="CR_4_5"): cv.enum(CODING_RATE),
            cv.Optional(CONF_CRC_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_DEVIATION, default="5kHz"): cv.All(
                cv.frequency, cv.int_range(min=0, max=100000)
            ),
            cv.Optional(CONF_DIO0_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_DIO1_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_FREQUENCY): validate_frequency,
            cv.Required(CONF_MODULATION): cv.enum(MOD),
            cv.Optional(CONF_ON_PACKET): automation.validate_automation(single=True),
            cv.Optional(CONF_PA_PIN, default="BOOST"): cv.enum(PA_PIN),
            cv.Optional(CONF_PA_POWER, default=17): cv.int_range(min=0, max=17),
            cv.Optional(CONF_PA_RAMP, default="40us"): cv.enum(RAMP),
            cv.Optional(CONF_PACKET_MODE): cv.boolean,
            cv.Optional(CONF_PAYLOAD_LENGTH, default=0): cv.templatable(
                cv.int_range(min=0, max=MAX_LONG_PACKET_LENGTH)
            ),
            cv.Optional(CONF_PREAMBLE_DETECT, default=0): cv.int_range(min=0, max=3),
            cv.Optional(CONF_PREAMBLE_ERRORS, default=0): cv.int_range(min=0, max=31),
            cv.Optional(CONF_PREAMBLE_POLARITY, default=0xAA): cv.All(
                cv.hex_int, cv.one_of(0xAA, 0x55)
            ),
            cv.Optional(CONF_PREAMBLE_SIZE, default=0): cv.uint16_t,
            cv.Required(CONF_RST_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_RX_FLOOR, default=-94): cv.float_range(min=-128, max=-1),
            cv.Optional(CONF_RX_START, default=True): cv.boolean,
            cv.Optional(CONF_SHAPING, default="NONE"): cv.enum(SHAPING),
            cv.Optional(CONF_SPREADING_FACTOR, default=7): cv.int_range(min=6, max=12),
            cv.Optional(CONF_SYNC_VALUE, default=[]): cv.ensure_list(cv.hex_uint8_t),
        },
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(True, 8e6, "mode0"))
    .add_extra(validate_config)
)


@dataclass
class SX127xData:
    # The long packet defines depend on every radio's config, so the first long packet radio adds them
    long_packet_defines_added: bool = False


def _get_data() -> SX127xData:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = SX127xData()
    return CORE.data[DOMAIN]


async def to_code(config: ConfigType) -> None:
    var = await spi.new_spi_component(config)
    if CONF_ON_PACKET in config:
        await automation.build_automation(
            var.get_packet_trigger(),
            [
                (cg.ByteView, "x"),
                (cg.float_, "rssi"),
                (cg.float_, "snr"),
            ],
            config[CONF_ON_PACKET],
        )
    await cg.add_pin(var.set_dio0_pin, config.get(CONF_DIO0_PIN))
    await cg.add_pin(var.set_dio1_pin, config.get(CONF_DIO1_PIN))
    await cg.add_pin(var.set_rst_pin, config[CONF_RST_PIN])
    cg.add(var.set_auto_cal(config[CONF_AUTO_CAL]))
    cg.add(var.set_bandwidth(config[CONF_BANDWIDTH]))
    cg.add_optional(var.set_afc_bandwidth, config.get(CONF_AFC_BANDWIDTH))
    cg.add(var.set_frequency(config[CONF_FREQUENCY]))
    cg.add(var.set_deviation(config[CONF_DEVIATION]))
    cg.add(var.set_modulation(config[CONF_MODULATION]))
    if config[CONF_MODULATION] != "LORA":
        cg.add(var.set_bitrate(config[CONF_BITRATE]))
        cg.add(var.set_bitsync(config[CONF_BITSYNC]))
        cg.add(var.set_packet_mode(config[CONF_PACKET_MODE]))
    cg.add(var.set_pa_pin(config[CONF_PA_PIN]))
    cg.add(var.set_pa_ramp(config[CONF_PA_RAMP]))
    cg.add(var.set_pa_power(config[CONF_PA_POWER]))
    cg.add(var.set_shaping(config[CONF_SHAPING]))
    cg.add(var.set_crc_enable(config[CONF_CRC_ENABLE]))
    if is_long_packet(config) and not (data := _get_data()).long_packet_defines_added:
        data.long_packet_defines_added = True
        cg.add_define("USE_SX127X_LONG_PACKET")
        # Each radio's own buffer gets this size, so it also fits the 255 bytes a short or LoRa radio needs
        cg.add_define(
            "SX127X_LONG_PACKET_BUFFER_SIZE",
            max(
                MAX_PACKET_SIZE,
                *(
                    long_packet_size(c)
                    for c in CORE.config[DOMAIN]
                    if is_long_packet(c)
                ),
            ),
        )
    if cg.is_template(config[CONF_PAYLOAD_LENGTH]):
        lambda_ = await cg.process_lambda(
            config[CONF_PAYLOAD_LENGTH],
            [(cg.ByteView, "x")],
            return_type=cg.int32,
        )
        cg.add(var.set_payload_length_lambda(lambda_))
    else:
        cg.add(var.set_payload_length(config[CONF_PAYLOAD_LENGTH]))
    cg.add(var.set_preamble_detect(config[CONF_PREAMBLE_DETECT]))
    cg.add(var.set_preamble_size(config[CONF_PREAMBLE_SIZE]))
    cg.add(var.set_preamble_polarity(config[CONF_PREAMBLE_POLARITY]))
    cg.add(var.set_preamble_errors(config[CONF_PREAMBLE_ERRORS]))
    cg.add(var.set_coding_rate(config[CONF_CODING_RATE]))
    cg.add(var.set_spreading_factor(config[CONF_SPREADING_FACTOR]))
    cg.add(var.set_sync_value(config[CONF_SYNC_VALUE]))
    cg.add(var.set_rx_floor(config[CONF_RX_FLOOR]))
    cg.add(var.set_rx_start(config[CONF_RX_START]))


NO_ARGS_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(SX127x),
    }
)


for _name, _call in (
    ("sx127x.run_image_cal", "run_image_cal()"),
    ("sx127x.set_mode_tx", "set_mode_tx()"),
    ("sx127x.set_mode_rx", "set_mode_rx()"),
    ("sx127x.set_mode_sleep", "set_mode_sleep()"),
    ("sx127x.set_mode_standby", "set_mode_standby()"),
):
    automation.register_apply_action(
        _name, NO_ARGS_ACTION_SCHEMA, automation.ApplyCall(_call)
    )


SEND_PACKET_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(SX127x),
        cv.Required(CONF_DATA): cv.templatable(validate_packet_data),
    },
    key=CONF_DATA,
)


automation.register_apply_action(
    "sx127x.send_packet",
    SEND_PACKET_ACTION_SCHEMA,
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})", stack=MAX_PACKET_SIZE),
)


SET_FREQUENCY_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(SX127x),
        cv.Required(CONF_FREQUENCY): cv.templatable(validate_frequency),
    },
    key=CONF_FREQUENCY,
)


automation.register_apply_action(
    "sx127x.set_frequency",
    SET_FREQUENCY_ACTION_SCHEMA,
    automation.ApplyField(CONF_FREQUENCY, "retune", cg.uint32),
)
