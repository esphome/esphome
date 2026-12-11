from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.const import (
    CONF_BANDWIDTH,
    CONF_BITRATE,
    CONF_CODING_RATE,
    CONF_CRC_ENABLE,
    CONF_DEVIATION,
    CONF_MODULATION,
    CONF_ON_PACKET,
    CONF_PA_POWER,
    CONF_PA_RAMP,
    CONF_PAYLOAD_LENGTH,
    CONF_PREAMBLE_DETECT,
    CONF_PREAMBLE_SIZE,
    CONF_RST_PIN,
    CONF_RX_START,
    CONF_SHAPING,
    CONF_SPREADING_FACTOR,
    CONF_SYNC_VALUE,
)
import esphome.config_validation as cv
from esphome.const import CONF_BUSY_PIN, CONF_DATA, CONF_FREQUENCY, CONF_IRQ_PIN
from esphome.core import TimePeriod
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

DOMAIN = "lr2021"
MULTI_CONF = True
CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["spi"]

CONF_LR2021_ID = "lr2021_id"

CONF_COLD = "cold"
CONF_CRC_INVERTED = "crc_inverted"
CONF_CRC_SIZE = "crc_size"
CONF_CRC_POLYNOMIAL = "crc_polynomial"
CONF_CRC_INITIAL = "crc_initial"
CONF_IRQ_DIO = "irq_dio"
CONF_REGULATOR = "regulator"
CONF_RX_BOOST = "rx_boost"
CONF_TCXO_VOLTAGE = "tcxo_voltage"
CONF_TCXO_DELAY = "tcxo_delay"
CONF_WHITENING_ENABLE = "whitening_enable"
CONF_WHITENING_INITIAL = "whitening_initial"

lr2021_ns = cg.esphome_ns.namespace("lr2021")
LR2021 = lr2021_ns.class_("LR2021", cg.Component)
LR2021Listener = lr2021_ns.class_("LR2021Listener")

# A listener registers itself in C++, so this reserves its slot and leaves the call out
_listener_slot = cg.slot_list("LR2021_LISTENER_COUNT", "register_listener", DOMAIN)


def request_listener_slot(radio: MockObj) -> None:
    """Reserve a listener slot on the radio, for a component that calls register_listener()."""
    _listener_slot(radio)


LR2021Bw = lr2021_ns.enum("LR2021Bw")
LR2021PacketType = lr2021_ns.enum("LR2021PacketType")
LR2021TcxoVoltage = lr2021_ns.enum("LR2021TcxoVoltage")
LR2021RampTime = lr2021_ns.enum("LR2021RampTime")
LR2021PulseShape = lr2021_ns.enum("LR2021PulseShape")
LR2021LoraCr = lr2021_ns.enum("LR2021LoraCr")
LR2021Regulator = lr2021_ns.enum("LR2021Regulator")

LORA_BW = {
    "7_8kHz": LR2021Bw.LR2021_BW_7810,
    "10_4kHz": LR2021Bw.LR2021_BW_10420,
    "15_6kHz": LR2021Bw.LR2021_BW_15630,
    "20_8kHz": LR2021Bw.LR2021_BW_20830,
    "31_3kHz": LR2021Bw.LR2021_BW_31250,
    "41_7kHz": LR2021Bw.LR2021_BW_41670,
    "62_5kHz": LR2021Bw.LR2021_BW_62500,
    "83_3kHz": LR2021Bw.LR2021_BW_83330,
    "101_6kHz": LR2021Bw.LR2021_BW_101560,
    "125_0kHz": LR2021Bw.LR2021_BW_125000,
    "203_1kHz": LR2021Bw.LR2021_BW_203130,
    "250_0kHz": LR2021Bw.LR2021_BW_250000,
    "406_3kHz": LR2021Bw.LR2021_BW_406250,
    "500_0kHz": LR2021Bw.LR2021_BW_500000,
    "812_5kHz": LR2021Bw.LR2021_BW_812500,
    "1000_0kHz": LR2021Bw.LR2021_BW_1000000,
}

FSK_BW = {
    "4_8kHz": LR2021Bw.LR2021_BW_4800,
    "5_8kHz": LR2021Bw.LR2021_BW_5800,
    "7_4kHz": LR2021Bw.LR2021_BW_7400,
    "9_7kHz": LR2021Bw.LR2021_BW_9700,
    "12_0kHz": LR2021Bw.LR2021_BW_12000,
    "14_9kHz": LR2021Bw.LR2021_BW_14900,
    "19_2kHz": LR2021Bw.LR2021_BW_19200,
    "23_1kHz": LR2021Bw.LR2021_BW_23100,
    "29_8kHz": LR2021Bw.LR2021_BW_29800,
    "38_5kHz": LR2021Bw.LR2021_BW_38500,
    "46_3kHz": LR2021Bw.LR2021_BW_46300,
    "59_5kHz": LR2021Bw.LR2021_BW_59500,
    "76_9kHz": LR2021Bw.LR2021_BW_76900,
    "92_6kHz": LR2021Bw.LR2021_BW_92600,
    "119_0kHz": LR2021Bw.LR2021_BW_119000,
    "153_8kHz": LR2021Bw.LR2021_BW_153800,
    "185_2kHz": LR2021Bw.LR2021_BW_185200,
    "238_1kHz": LR2021Bw.LR2021_BW_238100,
    "307_7kHz": LR2021Bw.LR2021_BW_307700,
    "370_4kHz": LR2021Bw.LR2021_BW_370400,
    "476_2kHz": LR2021Bw.LR2021_BW_476200,
    "555_6kHz": LR2021Bw.LR2021_BW_555600,
    "666_7kHz": LR2021Bw.LR2021_BW_666700,
    "769_2kHz": LR2021Bw.LR2021_BW_769200,
    "1111_0kHz": LR2021Bw.LR2021_BW_1111000,
    "2222_0kHz": LR2021Bw.LR2021_BW_2222000,
    "2666_0kHz": LR2021Bw.LR2021_BW_2666000,
    "3076_0kHz": LR2021Bw.LR2021_BW_3076000,
}

BW = {**LORA_BW, **FSK_BW}

CODING_RATE = LR2021LoraCr.options(
    "CR_4_5", "CR_4_6", "CR_4_7", "CR_4_8", prefix="LORA_"
)

MOD = {
    "LORA": LR2021PacketType.PACKET_TYPE_LORA,
    "FSK": LR2021PacketType.PACKET_TYPE_GFSK,
}

TCXO_VOLTAGE = LR2021TcxoVoltage.options(
    "1_6V",
    "1_7V",
    "1_8V",
    "2_2V",
    "2_4V",
    "2_7V",
    "3_0V",
    "3_3V",
    "NONE",
    prefix="TCXO_CTRL_",
)

RAMP = {
    f"{us}us": getattr(LR2021RampTime, f"PA_RAMP_{us}")
    for us in (2, 4, 8, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208)
    + (240, 272, 304)
}

SHAPING = {
    "GAUSSIAN_BT_0_3": LR2021PulseShape.GAUSSIAN_BT_0_3,
    "GAUSSIAN_BT_0_5": LR2021PulseShape.GAUSSIAN_BT_0_5,
    "GAUSSIAN_BT_0_7": LR2021PulseShape.GAUSSIAN_BT_0_7,
    "GAUSSIAN_BT_1_0": LR2021PulseShape.GAUSSIAN_BT_1_0,
    "NONE": LR2021PulseShape.NO_FILTER,
}

REGULATOR = {
    "LDO": LR2021Regulator.REGULATOR_LDO,
    "DCDC": LR2021Regulator.REGULATOR_DCDC,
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
FSK_MAX_PREAMBLE_SIZE = 0xFFFF // 8
# The radio sends packets of 1 to MAX_PACKET_SIZE bytes.
validate_packet_data = cv.All(validate_raw_data, cv.Length(min=1, max=MAX_PACKET_SIZE))


def validate_config(config: ConfigType) -> ConfigType:
    if config[CONF_MODULATION] == "LORA":
        if config[CONF_BANDWIDTH] not in LORA_BW:
            raise cv.Invalid(
                f"{config[CONF_BANDWIDTH]} is not available with LORA",
                path=[CONF_BANDWIDTH],
            )
        if len(config[CONF_SYNC_VALUE]) > 2:
            raise cv.Invalid(
                "A LoRa sync value is one byte, or two in the SX126x form",
                path=[CONF_SYNC_VALUE],
            )
    else:
        if config[CONF_BANDWIDTH] not in FSK_BW:
            raise cv.Invalid(
                f"{config[CONF_BANDWIDTH]} is not available with FSK",
                path=[CONF_BANDWIDTH],
            )
        # The FSK preamble is set in bits, in 16 bits
        if config[CONF_PREAMBLE_SIZE] > FSK_MAX_PREAMBLE_SIZE:
            raise cv.Invalid(
                f"An FSK preamble is at most {FSK_MAX_PREAMBLE_SIZE} bytes",
                path=[CONF_PREAMBLE_SIZE],
            )
    return config


# The sub-GHz path; the LR2021's 2.4 GHz path is not supported
validate_frequency = cv.All(cv.frequency, cv.int_range(min=int(150e6), max=int(1090e6)))


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LR2021),
            cv.Optional(CONF_BANDWIDTH, default="125_0kHz"): cv.enum(BW),
            cv.Optional(CONF_BITRATE, default=4800): cv.int_range(min=500, max=2000000),
            cv.Required(CONF_BUSY_PIN): pins.gpio_input_pin_schema,
            cv.Optional(CONF_CODING_RATE, default="CR_4_5"): cv.enum(CODING_RATE),
            cv.Optional(CONF_CRC_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_CRC_INVERTED, default=True): cv.boolean,
            cv.Optional(CONF_CRC_SIZE, default=2): cv.int_range(min=1, max=2),
            cv.Optional(CONF_CRC_POLYNOMIAL, default=0x1021): cv.All(
                cv.hex_int, cv.Range(min=0, max=0xFFFF)
            ),
            cv.Optional(CONF_CRC_INITIAL, default=0x1D0F): cv.All(
                cv.hex_int, cv.Range(min=0, max=0xFFFF)
            ),
            cv.Optional(CONF_DEVIATION, default="5kHz"): cv.All(
                cv.frequency, cv.int_range(min=600, max=500000)
            ),
            cv.Required(CONF_FREQUENCY): validate_frequency,
            # The pin the radio's interrupt DIO is wired to, and that DIO's number
            cv.Required(CONF_IRQ_PIN): pins.gpio_input_pin_schema,
            cv.Required(CONF_IRQ_DIO): cv.int_range(min=5, max=11),
            cv.Required(CONF_MODULATION): cv.enum(MOD),
            cv.Optional(CONF_ON_PACKET): automation.validate_automation(single=True),
            cv.Optional(CONF_PA_POWER, default=17): cv.int_range(min=-9, max=22),
            cv.Optional(CONF_PA_RAMP, default="48us"): cv.enum(RAMP),
            cv.Optional(CONF_PAYLOAD_LENGTH, default=0): cv.int_range(
                min=0, max=MAX_PACKET_SIZE
            ),
            cv.Optional(CONF_PREAMBLE_DETECT, default=2): cv.int_range(min=0, max=4),
            cv.Optional(CONF_PREAMBLE_SIZE, default=8): cv.int_range(min=1, max=65535),
            # DCDC needs the inductor between the LXA and LXB pins
            cv.Optional(CONF_REGULATOR, default="LDO"): cv.enum(REGULATOR, upper=True),
            cv.Required(CONF_RST_PIN): pins.gpio_output_pin_schema,
            # Receiver gain boost, from 0 (off) to 7, for more sensitivity at a higher current
            cv.Optional(CONF_RX_BOOST, default=0): cv.int_range(min=0, max=7),
            cv.Optional(CONF_RX_START, default=True): cv.boolean,
            cv.Optional(CONF_SHAPING, default="NONE"): cv.enum(SHAPING),
            cv.Optional(CONF_SPREADING_FACTOR, default=7): cv.int_range(min=5, max=12),
            cv.Optional(CONF_SYNC_VALUE, default=[]): cv.All(
                cv.ensure_list(cv.hex_uint8_t), cv.Length(max=8)
            ),
            cv.Optional(CONF_TCXO_VOLTAGE, default="NONE"): cv.enum(TCXO_VOLTAGE),
            cv.Optional(CONF_TCXO_DELAY, default="5ms"): cv.All(
                cv.positive_time_period_microseconds,
                cv.Range(max=TimePeriod(milliseconds=100)),
            ),
            cv.Optional(CONF_WHITENING_ENABLE, default=False): cv.boolean,
            cv.Optional(CONF_WHITENING_INITIAL, default=0x0100): cv.All(
                cv.hex_int, cv.Range(min=0, max=0xFFF)
            ),
        },
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(True, 8e6, "mode0"))
    .add_extra(validate_config)
)


FINAL_VALIDATE_SCHEMA = spi.final_validate_device_schema(
    DOMAIN, require_miso=True, require_mosi=True
)


async def to_code(config: ConfigType) -> None:
    var = await spi.new_spi_component(config)
    if CONF_ON_PACKET in config:
        await automation.build_callback_automation(
            var,
            "add_on_packet_callback",
            [
                (cg.ByteView, "x"),
                (cg.float_, "rssi"),
                (cg.float_, "snr"),
            ],
            config[CONF_ON_PACKET],
        )
    await cg.add_pin(var.set_irq_pin, config[CONF_IRQ_PIN])
    await cg.add_pin(var.set_rst_pin, config[CONF_RST_PIN])
    await cg.add_pin(var.set_busy_pin, config[CONF_BUSY_PIN])
    cg.add(var.set_irq_dio(config[CONF_IRQ_DIO]))
    cg.add(var.set_bandwidth(config[CONF_BANDWIDTH]))
    cg.add(var.set_frequency(config[CONF_FREQUENCY]))
    cg.add(var.set_deviation(config[CONF_DEVIATION]))
    cg.add(var.set_modulation(config[CONF_MODULATION]))
    cg.add(var.set_pa_ramp(config[CONF_PA_RAMP]))
    cg.add(var.set_pa_power(config[CONF_PA_POWER]))
    cg.add(var.set_shaping(config[CONF_SHAPING]))
    cg.add(var.set_bitrate(config[CONF_BITRATE]))
    cg.add(var.set_crc_enable(config[CONF_CRC_ENABLE]))
    cg.add(var.set_crc_inverted(config[CONF_CRC_INVERTED]))
    cg.add(var.set_crc_size(config[CONF_CRC_SIZE]))
    cg.add(var.set_crc_polynomial(config[CONF_CRC_POLYNOMIAL]))
    cg.add(var.set_crc_initial(config[CONF_CRC_INITIAL]))
    cg.add(var.set_payload_length(config[CONF_PAYLOAD_LENGTH]))
    cg.add(var.set_preamble_size(config[CONF_PREAMBLE_SIZE]))
    cg.add(var.set_preamble_detect(config[CONF_PREAMBLE_DETECT]))
    cg.add(var.set_regulator(config[CONF_REGULATOR]))
    cg.add(var.set_rx_boost(config[CONF_RX_BOOST]))
    cg.add(var.set_coding_rate(config[CONF_CODING_RATE]))
    cg.add(var.set_spreading_factor(config[CONF_SPREADING_FACTOR]))
    cg.add(var.set_sync_value(config[CONF_SYNC_VALUE]))
    cg.add(var.set_rx_start(config[CONF_RX_START]))
    cg.add(var.set_tcxo_voltage(config[CONF_TCXO_VOLTAGE]))
    cg.add(var.set_tcxo_delay(config[CONF_TCXO_DELAY]))
    cg.add(var.set_whitening_enable(config[CONF_WHITENING_ENABLE]))
    cg.add(var.set_whitening_initial(config[CONF_WHITENING_INITIAL]))


NO_ARGS_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(LR2021),
    }
)


for _name, _call in (
    ("lr2021.run_image_cal", "run_image_cal()"),
    ("lr2021.set_mode_tx", "set_mode_tx()"),
    ("lr2021.set_mode_rx", "set_mode_rx()"),
    ("lr2021.set_mode_standby", "set_mode_standby(lr2021::STDBY_XOSC)"),
):
    automation.register_apply_action(
        _name, NO_ARGS_ACTION_SCHEMA, automation.ApplyCall(_call)
    )

SET_MODE_SLEEP_ACTION_SCHEMA = automation.maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(LR2021),
        cv.Optional(CONF_COLD, default=False): cv.templatable(cv.boolean),
    }
)

automation.register_apply_action(
    "lr2021.set_mode_sleep",
    SET_MODE_SLEEP_ACTION_SCHEMA,
    automation.ApplyField(CONF_COLD, "set_mode_sleep", cg.bool_),
)


SEND_PACKET_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(LR2021),
        cv.Required(CONF_DATA): cv.templatable(validate_packet_data),
    },
    key=CONF_DATA,
)


automation.register_apply_action(
    "lr2021.send_packet",
    SEND_PACKET_ACTION_SCHEMA,
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})", stack=MAX_PACKET_SIZE),
)


SET_FREQUENCY_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(LR2021),
        cv.Required(CONF_FREQUENCY): cv.templatable(validate_frequency),
    },
    key=CONF_FREQUENCY,
)


automation.register_apply_action(
    "lr2021.set_frequency",
    SET_FREQUENCY_ACTION_SCHEMA,
    automation.ApplyField(CONF_FREQUENCY, "retune", cg.uint32),
)
