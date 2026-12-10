import math
from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_EFFECT, CONF_ENABLE_PIN, CONF_ID, CONF_SEQUENCE
from esphome.types import ConfigType

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["i2c"]
DOMAIN = "drv2605"
MULTI_CONF = True

CONF_ACTUATOR = "actuator"
CONF_AUTO_CALIBRATE = "auto_calibrate"
CONF_LIBRARY = "library"
CONF_OVERDRIVE_VOLTAGE = "overdrive_voltage"
CONF_RATED_VOLTAGE = "rated_voltage"
CONF_RESONANT_FREQUENCY = "resonant_frequency"
CONF_WAIT = "wait"

drv2605_ns = cg.esphome_ns.namespace("drv2605")
DRV2605Component = drv2605_ns.class_("DRV2605Component", cg.Component, i2c.I2CDevice)

ACTUATOR_ERM = "ERM"
ACTUATOR_LRA = "LRA"
# LIBRARY_SEL values: the TouchSense 2200 ERM libraries A to F, and the LRA library
LIBRARIES = {"A": 1, "B": 2, "C": 3, "D": 4, "E": 5, "F": 7, "LRA": 6}
MAX_EFFECT = 123
SEQUENCE_LENGTH = 8
SEQUENCE_WAIT = 0x80
MAX_WAIT_MS = 1270

# Volts per register step, from the DRV2605L datasheet
ERM_RATED_STEP = 21.18e-3
ERM_OVERDRIVE_STEP = 21.64e-3
LRA_RATED_STEP = 20.58e-3
LRA_OVERDRIVE_STEP = 21.32e-3
# The back-EMF sample time at its default, 300 us
SAMPLE_TIME_S = 300e-6


def _validate_config(config: ConfigType) -> ConfigType:
    lra = config[CONF_ACTUATOR] == ACTUATOR_LRA
    library = config.setdefault(CONF_LIBRARY, "LRA" if lra else "A")
    if lra != (library == "LRA"):
        raise cv.Invalid(
            f"library {library} does not suit an {config[CONF_ACTUATOR]} actuator",
            [CONF_LIBRARY],
        )
    if CONF_RESONANT_FREQUENCY in config and not lra:
        raise cv.Invalid(
            "resonant_frequency is only for an LRA actuator", [CONF_RESONANT_FREQUENCY]
        )
    if (
        lra
        and CONF_RESONANT_FREQUENCY not in config
        and (CONF_RATED_VOLTAGE in config or CONF_OVERDRIVE_VOLTAGE in config)
    ):
        raise cv.Invalid(
            "An LRA actuator's voltages need its resonant_frequency",
            [CONF_RESONANT_FREQUENCY],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DRV2605Component),
            cv.Optional(CONF_ENABLE_PIN): pins.gpio_output_pin_schema,
            cv.Required(CONF_ACTUATOR): cv.one_of(
                ACTUATOR_ERM, ACTUATOR_LRA, upper=True
            ),
            cv.Optional(CONF_LIBRARY): cv.one_of(*LIBRARIES, upper=True),
            cv.Optional(CONF_RATED_VOLTAGE): cv.All(
                cv.voltage, cv.Range(min=0.1, max=5.5)
            ),
            cv.Optional(CONF_OVERDRIVE_VOLTAGE): cv.All(
                cv.voltage, cv.Range(min=0.1, max=5.5)
            ),
            cv.Optional(CONF_RESONANT_FREQUENCY): cv.All(
                cv.frequency, cv.Range(min=45, max=370)
            ),
            cv.Optional(CONF_AUTO_CALIBRATE, default=True): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x5A)),
    _validate_config,
)


def _register(volts: float, step: float) -> int:
    return max(0, min(255, round(volts / step)))


def register_values(config: ConfigType) -> dict[str, int]:
    """The RATED_VOLTAGE, OD_CLAMP and DRIVE_TIME register values that the config sets."""
    values = {}
    rated = config.get(CONF_RATED_VOLTAGE)
    overdrive = config.get(CONF_OVERDRIVE_VOLTAGE)
    if config[CONF_ACTUATOR] == ACTUATOR_ERM:
        if rated is not None:
            values["rated_voltage"] = _register(rated, ERM_RATED_STEP)
        if overdrive is not None:
            values["overdrive_clamp"] = _register(overdrive, ERM_OVERDRIVE_STEP)
        return values
    if (frequency := config.get(CONF_RESONANT_FREQUENCY)) is None:
        return values
    if rated is not None:
        scale = math.sqrt(1 - (4 * SAMPLE_TIME_S + 300e-6) * frequency)
        values["rated_voltage"] = _register(rated * scale, LRA_RATED_STEP)
    if overdrive is not None:
        scale = math.sqrt(1 - frequency * 800e-6)
        values["overdrive_clamp"] = _register(overdrive / scale, LRA_OVERDRIVE_STEP)
    # Half the resonant period, as 0.5 ms plus 0.1 ms steps
    half_period_ms = 500 / frequency
    values["drive_time"] = max(0, min(31, round((half_period_ms - 0.5) / 0.1)))
    return values


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)
    if CONF_ENABLE_PIN in config:
        pin = await cg.gpio_pin_expression(config[CONF_ENABLE_PIN])
        cg.add(var.set_enable_pin(pin))
    if config[CONF_ACTUATOR] == ACTUATOR_LRA:
        cg.add(var.set_lra(True))
    cg.add(var.set_library(LIBRARIES[config[CONF_LIBRARY]]))
    values = register_values(config)
    if (value := values.get("rated_voltage")) is not None:
        cg.add(var.set_rated_voltage(value))
    if (value := values.get("overdrive_clamp")) is not None:
        cg.add(var.set_overdrive_clamp(value))
    if (value := values.get("drive_time")) is not None:
        cg.add(var.set_drive_time(value))
    if not config[CONF_AUTO_CALIBRATE]:
        cg.add(var.set_auto_calibrate(False))


def _sequence_entry(value: Any) -> int:
    if isinstance(value, dict):
        wait = cv.Schema(
            {
                cv.Required(CONF_WAIT): cv.All(
                    cv.positive_time_period_milliseconds,
                    cv.Range(max=cv.TimePeriod(milliseconds=MAX_WAIT_MS)),
                )
            }
        )(value)[CONF_WAIT]
        return SEQUENCE_WAIT | round(wait.total_milliseconds / 10)
    return cv.int_range(min=1, max=MAX_EFFECT)(value)


validate_sequence = cv.All(
    cv.ensure_list(_sequence_entry), cv.Length(min=1, max=SEQUENCE_LENGTH)
)

_PLAY_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(DRV2605Component),
            cv.Optional(CONF_EFFECT): cv.templatable(
                cv.int_range(min=1, max=MAX_EFFECT)
            ),
            cv.Optional(CONF_SEQUENCE): cv.templatable(validate_sequence),
        }
    ),
    cv.has_exactly_one_key(CONF_EFFECT, CONF_SEQUENCE),
)


def play_action_schema(value: Any) -> ConfigType:
    """The full form, or just the effect; unlike cv.maybe_simple_value, a mapping is never wrapped."""
    if not isinstance(value, dict):
        value = {CONF_EFFECT: value}
    return _PLAY_SCHEMA(value)


play_action_schema.inner_schema = _PLAY_SCHEMA


automation.register_apply_action(
    "drv2605.play",
    play_action_schema,
    automation.ApplyField(CONF_EFFECT, "play_effect", cg.uint8),
    automation.ApplyBytes(CONF_SEQUENCE, "play_sequence({})", stack=SEQUENCE_LENGTH),
)

ID_SCHEMA = automation.maybe_simple_id({cv.GenerateID(): cv.use_id(DRV2605Component)})

automation.register_apply_action(
    "drv2605.stop",
    ID_SCHEMA,
    automation.ApplyCall("stop()"),
)

automation.register_apply_condition(
    "drv2605.is_playing",
    ID_SCHEMA,
    "is_playing()",
)
