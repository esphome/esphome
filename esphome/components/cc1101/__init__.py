from typing import Any

from esphome import automation, pins
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import spi
from esphome.components.const import CONF_CRC_ENABLE, CONF_ON_PACKET, CONF_PACKET_MODE
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_DATA,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_OUTPUT_POWER,
    CONF_VALUE,
    CONF_WAIT_TIME,
)
from esphome.types import ConfigType

CODEOWNERS = ["@lygris", "@gabest11"]
DEPENDENCIES = ["spi"]
DOMAIN = "cc1101"
MULTI_CONF = True

ns = cg.esphome_ns.namespace("cc1101")
CC1101Component = ns.class_("CC1101Component", cg.Component, spi.SPIDevice)
CC1101Listener = ns.class_("CC1101Listener")
PACKET_TYPE = cg.std_vector.template(cg.uint8)
RX_FIFO_SIZE = 64

# Config keys
CONF_CC1101_ID = "cc1101_id"
CONF_RX_ATTENUATION = "rx_attenuation"
CONF_DC_BLOCKING_FILTER = "dc_blocking_filter"
CONF_FREQUENCY_OFFSET = "frequency_offset"
CONF_IF_FREQUENCY = "if_frequency"
CONF_FILTER_BANDWIDTH = "filter_bandwidth"
CONF_CHANNEL_SPACING = "channel_spacing"
CONF_FSK_DEVIATION = "fsk_deviation"
CONF_MSK_DEVIATION = "msk_deviation"
CONF_SYMBOL_RATE = "symbol_rate"
CONF_SYNC_MODE = "sync_mode"
CONF_CARRIER_SENSE_ABOVE_THRESHOLD = "carrier_sense_above_threshold"
CONF_MODULATION_TYPE = "modulation_type"
CONF_MANCHESTER = "manchester"
CONF_NUM_PREAMBLE = "num_preamble"
CONF_SYNC1 = "sync1"
CONF_SYNC0 = "sync0"
CONF_MAGN_TARGET = "magn_target"
CONF_MAX_LNA_GAIN = "max_lna_gain"
CONF_MAX_DVGA_GAIN = "max_dvga_gain"
CONF_CARRIER_SENSE_ABS_THR = "carrier_sense_abs_thr"
CONF_CARRIER_SENSE_REL_THR = "carrier_sense_rel_thr"
CONF_LNA_PRIORITY = "lna_priority"
CONF_FILTER_LENGTH_FSK_MSK = "filter_length_fsk_msk"
CONF_FILTER_LENGTH_ASK_OOK = "filter_length_ask_ook"
CONF_FREEZE = "freeze"
CONF_HYST_LEVEL = "hyst_level"
CONF_FOC_BS_CS_GATE = "foc_bs_cs_gate"
CONF_FOC_LIMIT = "foc_limit"
CONF_FOC_PRE_K = "foc_pre_k"
CONF_FOC_POST_K = "foc_post_k"
CONF_BS_LIMIT = "bs_limit"
CONF_BS_PRE_KI = "bs_pre_ki"
CONF_BS_PRE_KP = "bs_pre_kp"
CONF_BS_POST_KI = "bs_post_ki"
CONF_BS_POST_KP = "bs_post_kp"

# Packet mode config keys
CONF_PACKET_LENGTH = "packet_length"
CONF_WHITENING = "whitening"
CONF_GDO0_PIN = "gdo0_pin"

# Enums
SyncMode = ns.enum("SyncMode", True)
SYNC_MODE = SyncMode.options("None", "15/16", "16/16", "30/32", prefix="SYNC_MODE_")

Modulation = ns.enum("Modulation", True)
MODULATION = Modulation.options(
    "2-FSK", "GFSK", "ASK/OOK", "4-FSK", "MSK", prefix="MODULATION_"
)

RxAttenuation = ns.enum("RxAttenuation", True)
RX_ATTENUATION = RxAttenuation.options(
    "0dB", "6dB", "12dB", "18dB", prefix="RX_ATTENUATION_"
)

MagnTarget = ns.enum("MagnTarget", True)
MAGN_TARGET = MagnTarget.options(
    "24dB",
    "27dB",
    "30dB",
    "33dB",
    "36dB",
    "38dB",
    "40dB",
    "42dB",
    prefix="MAGN_TARGET_",
)

MaxLnaGain = ns.enum("MaxLnaGain", True)
MAX_LNA_GAIN = {
    "Default": MaxLnaGain.MAX_LNA_GAIN_DEFAULT,
    "2.6dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_2P6DB,
    "6.1dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_6P1DB,
    "7.4dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_7P4DB,
    "9.2dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_9P2DB,
    "11.5dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_11P5DB,
    "14.6dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_14P6DB,
    "17.1dB": MaxLnaGain.MAX_LNA_GAIN_MINUS_17P1DB,
}

MaxDvgaGain = ns.enum("MaxDvgaGain", True)
MAX_DVGA_GAIN = {
    "Default": MaxDvgaGain.MAX_DVGA_GAIN_DEFAULT,
    "-1": MaxDvgaGain.MAX_DVGA_GAIN_MINUS_1,
    "-2": MaxDvgaGain.MAX_DVGA_GAIN_MINUS_2,
    "-3": MaxDvgaGain.MAX_DVGA_GAIN_MINUS_3,
}

CarrierSenseRelThr = ns.enum("CarrierSenseRelThr", True)
CARRIER_SENSE_REL_THR = {
    "Default": CarrierSenseRelThr.CARRIER_SENSE_REL_THR_DEFAULT,
    "+6dB": CarrierSenseRelThr.CARRIER_SENSE_REL_THR_PLUS_6DB,
    "+10dB": CarrierSenseRelThr.CARRIER_SENSE_REL_THR_PLUS_10DB,
    "+14dB": CarrierSenseRelThr.CARRIER_SENSE_REL_THR_PLUS_14DB,
}

FilterLengthFskMsk = ns.enum("FilterLengthFskMsk", True)
FILTER_LENGTH_FSK_MSK = {
    "8": FilterLengthFskMsk.FILTER_LENGTH_8DB,
    "16": FilterLengthFskMsk.FILTER_LENGTH_16DB,
    "32": FilterLengthFskMsk.FILTER_LENGTH_32DB,
    "64": FilterLengthFskMsk.FILTER_LENGTH_64DB,
}

FilterLengthAskOok = ns.enum("FilterLengthAskOok", True)
FILTER_LENGTH_ASK_OOK = FilterLengthAskOok.options(
    "4dB", "8dB", "12dB", "16dB", prefix="FILTER_LENGTH_"
)

Freeze = ns.enum("Freeze", True)
FREEZE = Freeze.options(
    "Default", "On Sync", "Analog Only", "Analog And Digital", prefix="FREEZE_"
)

WaitTime = ns.enum("WaitTime", True)
WAIT_TIME = {
    "8": WaitTime.WAIT_TIME_8_SAMPLES,
    "16": WaitTime.WAIT_TIME_16_SAMPLES,
    "24": WaitTime.WAIT_TIME_24_SAMPLES,
    "32": WaitTime.WAIT_TIME_32_SAMPLES,
}

HystLevel = ns.enum("HystLevel", True)
HYST_LEVEL = HystLevel.options("None", "Low", "Medium", "High", prefix="HYST_LEVEL_")

FocLimit = ns.enum("FocLimit", True)
FOC_LIMIT = FocLimit.options("Disabled", "BW/8", "BW/4", "BW/2", prefix="FOC_LIMIT_")

FocPreK = ns.enum("FocPreK", True)
FOC_PRE_K = FocPreK.options("K", "2K", "3K", "4K", prefix="FOC_PRE_K_")

FocPostK = ns.enum("FocPostK", True)
FOC_POST_K = FocPostK.options("Same", "K/2", prefix="FOC_POST_K_")

BsLimit = ns.enum("BsLimit", True)
BS_LIMIT = {
    "Disabled": BsLimit.BS_LIMIT_DISABLED,
    "3.125%": BsLimit.BS_LIMIT_3P125_PERCENT,
    "6.25%": BsLimit.BS_LIMIT_6P25_PERCENT,
    "12.5%": BsLimit.BS_LIMIT_12P5_PERCENT,
}

BsPreKi = ns.enum("BsPreKi", True)
BS_PRE_KI = BsPreKi.options("KI", "2KI", "3KI", "4KI", prefix="BS_PRE_KI_")

BsPreKp = ns.enum("BsPreKp", True)
BS_PRE_KP = BsPreKp.options("KP", "2KP", "3KP", "4KP", prefix="BS_PRE_KP_")

BsPostKi = ns.enum("BsPostKi", True)
BS_POST_KI = BsPostKi.options("Same", "KI/2", prefix="BS_POST_KI_")

BsPostKp = ns.enum("BsPostKp", True)
BS_POST_KP = BsPostKp.options("Same", "KP", prefix="BS_POST_KP_")

# Optional settings to generate setter calls for
CONFIG_MAP = {
    cv.Optional(CONF_OUTPUT_POWER, default=10): cv.float_range(min=-30.0, max=11.0),
    cv.Optional(CONF_RX_ATTENUATION, default="0dB"): cv.enum(
        RX_ATTENUATION, upper=False
    ),
    cv.Optional(CONF_DC_BLOCKING_FILTER, default=True): cv.boolean,
    cv.Optional(CONF_FREQUENCY, default="433.92MHz"): cv.All(
        cv.frequency, cv.float_range(min=300.0e6, max=928.0e6)
    ),
    cv.Optional(CONF_FREQUENCY_OFFSET): cv.All(
        cv.frequency, cv.float_range(min=-200000, max=200000)
    ),
    cv.Optional(CONF_IF_FREQUENCY, default="153kHz"): cv.All(
        cv.frequency, cv.float_range(min=25000, max=788000)
    ),
    cv.Optional(CONF_FILTER_BANDWIDTH, default="203kHz"): cv.All(
        cv.frequency, cv.float_range(min=58000, max=812000)
    ),
    cv.Optional(CONF_CHANNEL, default=0): cv.uint8_t,
    cv.Optional(CONF_CHANNEL_SPACING, default="200kHz"): cv.All(
        cv.frequency, cv.float_range(min=25000, max=405000)
    ),
    cv.Optional(CONF_FSK_DEVIATION): cv.All(
        cv.frequency, cv.float_range(min=1500, max=381000)
    ),
    cv.Optional(CONF_MSK_DEVIATION): cv.int_range(min=1, max=8),
    cv.Optional(CONF_SYMBOL_RATE, default=5000): cv.float_range(min=600, max=500000),
    cv.Optional(CONF_SYNC_MODE, default="16/16"): cv.enum(SYNC_MODE, upper=False),
    cv.Optional(CONF_CARRIER_SENSE_ABOVE_THRESHOLD, default=False): cv.boolean,
    cv.Optional(CONF_MODULATION_TYPE, default="ASK/OOK"): cv.enum(
        MODULATION, upper=False
    ),
    cv.Optional(CONF_MANCHESTER, default=False): cv.boolean,
    cv.Optional(CONF_NUM_PREAMBLE, default=2): cv.int_range(min=0, max=7),
    cv.Optional(CONF_SYNC1, default=0xD3): cv.hex_uint8_t,
    cv.Optional(CONF_SYNC0, default=0x91): cv.hex_uint8_t,
    cv.Optional(CONF_MAGN_TARGET, default="42dB"): cv.enum(MAGN_TARGET, upper=False),
    cv.Optional(CONF_MAX_LNA_GAIN, default="Default"): cv.enum(
        MAX_LNA_GAIN, upper=False
    ),
    cv.Optional(CONF_MAX_DVGA_GAIN, default="-3"): cv.enum(MAX_DVGA_GAIN, upper=False),
    cv.Optional(CONF_CARRIER_SENSE_ABS_THR): cv.int_range(min=-8, max=7),
    cv.Optional(CONF_CARRIER_SENSE_REL_THR): cv.enum(
        CARRIER_SENSE_REL_THR, upper=False
    ),
    cv.Optional(CONF_LNA_PRIORITY, default=False): cv.boolean,
    cv.Optional(CONF_FILTER_LENGTH_FSK_MSK): cv.enum(
        FILTER_LENGTH_FSK_MSK, upper=False
    ),
    cv.Optional(CONF_FILTER_LENGTH_ASK_OOK): cv.enum(
        FILTER_LENGTH_ASK_OOK, upper=False
    ),
    cv.Optional(CONF_FREEZE): cv.enum(FREEZE, upper=False),
    cv.Optional(CONF_WAIT_TIME, default="32"): cv.enum(WAIT_TIME, upper=False),
    cv.Optional(CONF_HYST_LEVEL): cv.enum(HYST_LEVEL, upper=False),
    cv.Optional(CONF_FOC_BS_CS_GATE): cv.boolean,
    cv.Optional(CONF_FOC_LIMIT): cv.enum(FOC_LIMIT, upper=False),
    cv.Optional(CONF_FOC_PRE_K): cv.enum(FOC_PRE_K, upper=False),
    cv.Optional(CONF_FOC_POST_K): cv.enum(FOC_POST_K, upper=False),
    cv.Optional(CONF_BS_LIMIT): cv.enum(BS_LIMIT, upper=False),
    cv.Optional(CONF_BS_PRE_KI): cv.enum(BS_PRE_KI, upper=False),
    cv.Optional(CONF_BS_PRE_KP): cv.enum(BS_PRE_KP, upper=False),
    cv.Optional(CONF_BS_POST_KI): cv.enum(BS_POST_KI, upper=False),
    cv.Optional(CONF_BS_POST_KP): cv.enum(BS_POST_KP, upper=False),
    cv.Optional(CONF_PACKET_MODE, default=False): cv.boolean,
    cv.Optional(CONF_CRC_ENABLE, default=False): cv.boolean,
    cv.Optional(CONF_WHITENING, default=False): cv.boolean,
}


def _is_long_packet(packet_length: Any) -> bool:
    """A packet_length that does not fit the RX FIFO, or is a lambda."""
    return cg.is_template(packet_length) or (packet_length or 0) > RX_FIFO_SIZE


def _validate_packet_mode(config: ConfigType) -> ConfigType:
    packet_mode = config.get(CONF_PACKET_MODE, False)
    packet_length = config.get(CONF_PACKET_LENGTH)
    if packet_mode:
        if CONF_GDO0_PIN not in config:
            raise cv.Invalid("gdo0_pin is required when packet_mode is enabled")
        if packet_length is None:
            raise cv.Invalid("packet_length is required when packet_mode is enabled")
    elif cg.is_template(packet_length):
        raise cv.Invalid("packet_mode is required when packet_length is a lambda")
    if (
        packet_mode
        and _is_long_packet(packet_length)
        and config.get(CONF_CRC_ENABLE, False)
    ):
        raise cv.Invalid(
            "crc_enable is not supported with packet_length > 64 or a lambda"
        )
    return config


def _validate_manchester(config: ConfigType) -> ConfigType:
    modulation = config[CONF_MODULATION_TYPE]
    if config[CONF_MANCHESTER] and modulation in ("4-FSK", "MSK"):
        raise cv.Invalid(
            f"manchester is not supported with modulation_type {modulation} "
            "(CC1101 datasheet, section 16)",
            path=[CONF_MANCHESTER],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CC1101Component),
            cv.Optional(CONF_GDO0_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_PACKET_LENGTH): cv.templatable(
                cv.int_range(min=0, max=1024)
            ),
            cv.Optional(CONF_ON_PACKET): automation.validate_automation(single=True),
        }
    )
    .extend(CONFIG_MAP)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(cs_pin_required=True)),
    _validate_packet_mode,
    _validate_manchester,
)


async def to_code(config):
    var = await spi.new_spi_component(config)

    for opt in CONFIG_MAP:
        key = opt.schema
        cg.add_optional(getattr(var, f"set_{key}"), config.get(key))

    await cg.add_pin(var.set_gdo0_pin, config.get(CONF_GDO0_PIN))
    if (packet_length := config.get(CONF_PACKET_LENGTH)) is not None:
        # packet_mode can also be switched on at run time, so this does not check it
        if _is_long_packet(packet_length):
            cg.add_define("USE_CC1101_LONG_PACKET")
        if cg.is_template(packet_length):
            lambda_ = await cg.process_lambda(
                packet_length,
                [(PACKET_TYPE.operator("ref").operator("const"), "x")],
                return_type=cg.int32,
            )
            cg.add(var.set_packet_length_lambda(lambda_))
        else:
            cg.add(var.set_packet_length(packet_length))
    if (on_packet := config.get(CONF_ON_PACKET)) is not None:
        cg.add_define("USE_CC1101_PACKET_TRIGGER")
        args = [
            (PACKET_TYPE, "x"),
            (cg.float_, "freq_offset"),
            (cg.float_, "rssi"),
            (cg.uint8, "lqi"),
        ]
        cg.add(
            var.set_on_packet(
                await automation.build_trigger_callback(args, on_packet, params=args)
            )
        )


CC1101_ACTION_SCHEMA = cv.Schema(
    maybe_simple_id({cv.GenerateID(CONF_ID): cv.use_id(CC1101Component)})
)


for _name, _call in (
    ("cc1101.begin_tx", "begin_tx()"),
    ("cc1101.begin_rx", "begin_rx()"),
    ("cc1101.reset", "reset()"),
    ("cc1101.set_idle", "set_idle()"),
    ("cc1101.power_down", "power_down()"),
    ("cc1101.wake_up", "wake_up()"),
):
    automation.register_apply_action(
        _name, CC1101_ACTION_SCHEMA, automation.ApplyCall(_call)
    )


def validate_raw_data(value):
    if isinstance(value, str):
        return value.encode("utf-8")
    if isinstance(value, list):
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        "data must either be a string wrapped in quotes or a list of bytes"
    )


SEND_PACKET_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(CC1101Component),
        # TX FIFO size
        cv.Required(CONF_DATA): cv.templatable(
            cv.All(validate_raw_data, cv.Length(max=64))
        ),
    },
    key=CONF_DATA,
)


automation.register_apply_action(
    "cc1101.send_packet",
    SEND_PACKET_ACTION_SCHEMA,
    automation.ApplyBytes(CONF_DATA, "transmit_packet({})"),
)


_CONFIG_VALIDATORS = {opt.schema: validator for opt, validator in CONFIG_MAP.items()}

# Each key has a set_<key> action validated exactly like the config option.
_SETTER_ACTIONS = (
    (CONF_FREQUENCY, cg.float_),
    (CONF_FREQUENCY_OFFSET, cg.float_),
    (CONF_OUTPUT_POWER, cg.float_),
    (CONF_MODULATION_TYPE, Modulation),
    (CONF_SYMBOL_RATE, cg.float_),
    (CONF_RX_ATTENUATION, RxAttenuation),
    (CONF_DC_BLOCKING_FILTER, cg.bool_),
    (CONF_MANCHESTER, cg.bool_),
    (CONF_FILTER_BANDWIDTH, cg.float_),
    (CONF_FSK_DEVIATION, cg.float_),
    (CONF_MSK_DEVIATION, cg.uint8),
    (CONF_CHANNEL, cg.uint8),
    (CONF_CHANNEL_SPACING, cg.float_),
    (CONF_IF_FREQUENCY, cg.float_),
)


def _register_setter_actions() -> None:
    for conf_key, value_type in _SETTER_ACTIONS:
        automation.register_apply_action(
            f"cc1101.set_{conf_key}",
            cv.maybe_simple_value(
                {
                    cv.GenerateID(): cv.use_id(CC1101Component),
                    cv.Required(CONF_VALUE): cv.templatable(
                        _CONFIG_VALIDATORS[conf_key]
                    ),
                },
                key=CONF_VALUE,
            ),
            automation.ApplyField(CONF_VALUE, f"set_{conf_key}", value_type),
        )


_register_setter_actions()
