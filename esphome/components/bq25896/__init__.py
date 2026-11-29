from collections.abc import Callable
from dataclasses import dataclass

import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    CONF_CHARGE_CURRENT,
    CONF_CHARGE_ENABLED,
    CONF_INPUT_CURRENT_LIMIT,
    CONF_PRECHARGE_CURRENT,
)
import esphome.config_validation as cv
from esphome.const import CONF_UPDATE_INTERVAL, CONF_WATCHDOG, SCHEDULER_DONT_RUN
from esphome.core import HexInt, TimePeriod
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["i2c"]
DOMAIN = "bq25896"
MULTI_CONF = True

bq25896_ns = cg.esphome_ns.namespace("bq25896")
BQ25896Component = bq25896_ns.class_(
    "BQ25896Component", cg.PollingComponent, i2c.I2CDevice
)
BQ25896RegisterWrite = bq25896_ns.struct("BQ25896RegisterWrite")

CONF_BQ25896_ID = "bq25896_id"
BQ25896BaseSchema = cv.Schema(
    {
        cv.GenerateID(CONF_BQ25896_ID): cv.use_id(BQ25896Component),
    }
)
BQ25896StatusRegisters = bq25896_ns.class_("BQ25896StatusRegisters")
STATUS_PUBLISHER = cg.HubFunction(
    "status",
    cg.void,
    [(BQ25896StatusRegisters.const_ref(), "status")],
    define="USE_BQ25896_STATUS_PUBLISHER",
)
STATUS = STATUS_PUBLISHER.param("status")
DUMP = cg.HubFunction(
    "dump",
    cg.void,
    [(cg.const_char_ptr, "tag")],
    define="USE_BQ25896_STATUS_PUBLISHER",
)
DUMP_TAG = DUMP.param("tag")
# Offsets into the status registers
SYSTEM_STATUS = 0  # REG0B
FAULT_STATUS = 1  # REG0C

CONF_CHARGE_VOLTAGE = "charge_voltage"
CONF_ILIM_PIN_ENABLED = "ilim_pin_enabled"
CONF_MINIMUM_SYSTEM_VOLTAGE = "minimum_system_voltage"
CONF_TERMINATION_CURRENT = "termination_current"

REG_INPUT_SOURCE = 0x00
REG_CHARGE_CONTROL = 0x03
REG_CHARGE_CURRENT = 0x04
REG_PRECHARGE_TERMINATION = 0x05
REG_CHARGE_VOLTAGE = 0x06
REG_TIMER_CONTROL = 0x07
EN_ILIM = 0x40  # REG00[6]
CHG_CONFIG = 0x10  # REG03[4]

# WATCHDOG, REG07[5:4]. When it expires, all but the input limits go back to their reset values.
WATCHDOG_CHOICES = {"disabled": 0, "40s": 1, "80s": 2, "160s": 3}
WATCHDOG_SHIFT = 4
# A poll with ADC sensors waits 1 s for the conversion; a shorter interval would restart it before it is read
MIN_UPDATE_INTERVAL = TimePeriod(seconds=2)


@dataclass(frozen=True, kw_only=True)
class _Field:
    """A register field that holds (value - offset) / step."""

    key: str
    register: int
    shift: int
    width: int
    offset: float
    step: float
    maximum: float
    validator: Callable[[object], float]
    # The reset value; None leaves the field as the chip has it
    default: str | None


_FIELDS = (
    # The chip sets IINLIM itself after it has detected the input source
    _Field(
        key=CONF_INPUT_CURRENT_LIMIT,
        register=REG_INPUT_SOURCE,
        shift=0,
        width=6,
        offset=0.1,
        step=0.05,
        maximum=3.25,
        validator=cv.current,
        default=None,
    ),
    _Field(
        key=CONF_MINIMUM_SYSTEM_VOLTAGE,
        register=REG_CHARGE_CONTROL,
        shift=1,
        width=3,
        offset=3.0,
        step=0.1,
        maximum=3.7,
        validator=cv.voltage,
        default="3.5V",
    ),
    # Codes above 3008 mA are clamped by the chip
    _Field(
        key=CONF_CHARGE_CURRENT,
        register=REG_CHARGE_CURRENT,
        shift=0,
        width=7,
        offset=0.0,
        step=0.064,
        maximum=3.008,
        validator=cv.current,
        default="2048mA",
    ),
    _Field(
        key=CONF_PRECHARGE_CURRENT,
        register=REG_PRECHARGE_TERMINATION,
        shift=4,
        width=4,
        offset=0.064,
        step=0.064,
        maximum=1.024,
        validator=cv.current,
        default="128mA",
    ),
    _Field(
        key=CONF_TERMINATION_CURRENT,
        register=REG_PRECHARGE_TERMINATION,
        shift=0,
        width=4,
        offset=0.064,
        step=0.064,
        maximum=1.024,
        validator=cv.current,
        default="256mA",
    ),
    _Field(
        key=CONF_CHARGE_VOLTAGE,
        register=REG_CHARGE_VOLTAGE,
        shift=2,
        width=6,
        offset=3.84,
        step=0.016,
        maximum=4.608,
        validator=cv.voltage,
        default="4.208V",
    ),
)
# The order of the writes: watchdog first, so the chip stays in host mode while the rest is written, and
# charging is enabled last, with its limits already set
WRITE_ORDER = (
    REG_TIMER_CONTROL,
    REG_INPUT_SOURCE,
    REG_CHARGE_CURRENT,
    REG_PRECHARGE_TERMINATION,
    REG_CHARGE_VOLTAGE,
    REG_CHARGE_CONTROL,
)


def _field_code(field: _Field, value: float) -> float:
    return (value - field.offset) / field.step


def _field_validator(field: _Field) -> Callable[[object], float]:
    def check_step(value: float) -> float:
        code = _field_code(field, value)
        if not -1e-6 <= code <= (field.maximum - field.offset) / field.step + 1e-6 or (
            abs(code - round(code)) > 1e-6
        ):
            raise cv.Invalid(
                f"Must be {field.offset:g} to {field.maximum:g} in steps of {field.step:g}"
            )
        return value

    return cv.All(field.validator, check_step)


def _check_watchdog(config: ConfigType) -> ConfigType:
    """Only the poll feeds the watchdog and restores the configuration after a charger reset."""
    if config[CONF_UPDATE_INTERVAL] < MIN_UPDATE_INTERVAL:
        raise cv.Invalid(
            f"{CONF_UPDATE_INTERVAL} must be at least {MIN_UPDATE_INTERVAL}: a poll waits 1 s for the ADC",
            path=[CONF_UPDATE_INTERVAL],
        )
    if config[CONF_UPDATE_INTERVAL].total_milliseconds == SCHEDULER_DONT_RUN:
        raise cv.Invalid(
            f"{CONF_UPDATE_INTERVAL} cannot be never: the poll restores the charger configuration after a reset",
            path=[CONF_UPDATE_INTERVAL],
        )
    if not (code := WATCHDOG_CHOICES[config[CONF_WATCHDOG]]):
        return config
    period = 20 << code
    if config[CONF_UPDATE_INTERVAL] >= TimePeriod(seconds=period):
        raise cv.Invalid(
            f"{CONF_UPDATE_INTERVAL} must be shorter than the {period} s watchdog, "
            f"or the watchdog resets the charger between polls",
            path=[CONF_UPDATE_INTERVAL],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BQ25896Component),
            **{
                cv.Optional(field.key, default=field.default)
                if field.default is not None
                else cv.Optional(field.key): _field_validator(field)
                for field in _FIELDS
            },
            # Left out, the board's pull-up or pull-down on the ILIM pin decides
            cv.Optional(CONF_ILIM_PIN_ENABLED): cv.boolean,
            cv.Optional(CONF_CHARGE_ENABLED, default=True): cv.boolean,
            cv.Optional(CONF_WATCHDOG, default="disabled"): cv.enum(
                WATCHDOG_CHOICES, lower=True
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x6B)),
    _check_watchdog,
)


def build_writes(config: ConfigType) -> list[tuple[int, int, int]]:
    """The (register, mask, value) writes the configuration needs, in write order."""
    masks = dict.fromkeys(WRITE_ORDER, 0)
    values = dict.fromkeys(WRITE_ORDER, 0)

    def put(register: int, mask: int, value: int) -> None:
        masks[register] |= mask
        values[register] |= value & mask

    for field in _FIELDS:
        if (value := config.get(field.key)) is not None:
            mask = ((1 << field.width) - 1) << field.shift
            put(field.register, mask, round(_field_code(field, value)) << field.shift)
    if (ilim := config.get(CONF_ILIM_PIN_ENABLED)) is not None:
        put(REG_INPUT_SOURCE, EN_ILIM, EN_ILIM if ilim else 0)
    put(
        REG_CHARGE_CONTROL,
        CHG_CONFIG,
        CHG_CONFIG if config[CONF_CHARGE_ENABLED] else 0,
    )
    put(
        REG_TIMER_CONTROL,
        0x3 << WATCHDOG_SHIFT,
        WATCHDOG_CHOICES[config[CONF_WATCHDOG]] << WATCHDOG_SHIFT,
    )
    return [(reg, masks[reg], values[reg]) for reg in WRITE_ORDER if masks[reg]]


async def to_code(config: ConfigType) -> None:
    writes = build_writes(config)
    # In flash: the chip only needs it again after a charger reset
    table = cg.shared_progmem_array(
        "bq25896_config",
        BQ25896RegisterWrite,
        cg.ArrayInitializer(
            *(
                cg.StructInitializer(
                    BQ25896RegisterWrite,
                    ("reg", HexInt(reg)),
                    ("mask", HexInt(mask)),
                    ("value", HexInt(value)),
                )
                for reg, mask, value in writes
            )
        ),
    )
    await i2c.new_i2c_component(
        config,
        table,
        len(writes),
        WATCHDOG_CHOICES[config[CONF_WATCHDOG]] != 0,
    )
