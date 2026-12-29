import math
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.audio_dac import AudioDac
from esphome.components.const import CONF_ENABLED
import esphome.config_validation as cv
from esphome.const import (
    CONF_FILTERS,
    CONF_FREQUENCY,
    CONF_GAIN,
    CONF_ID,
    CONF_MODE,
    CONF_SAMPLE_RATE,
)
from esphome.core import CORE, EsphomeError, HexInt
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@kbx81"]
DEPENDENCIES = ["i2c"]

CONF_EQUALIZER = "equalizer"
CONF_Q = "q"

# Processing block PRB_P1 has three biquads per channel
MAX_FILTERS = 3
# Rounded to 24 bits, a filter just below half the sample rate is not stable
MAX_FREQUENCY_RATIO = 0.49

aic3204_ns = cg.esphome_ns.namespace("aic3204")
AIC3204 = aic3204_ns.class_("AIC3204", AudioDac, cg.Component, i2c.I2CDevice)
AIC3204EqualizerFilter = aic3204_ns.struct("AIC3204EqualizerFilter")


def _validate_filter_frequencies(config: ConfigType) -> ConfigType:
    limit = config[CONF_SAMPLE_RATE] * MAX_FREQUENCY_RATIO
    for index, conf in enumerate(config[CONF_FILTERS]):
        if conf[CONF_FREQUENCY] > limit:
            raise cv.Invalid(
                f"The frequency must be at most {limit:.0f} Hz (49% of the sample rate)",
                path=[CONF_FILTERS, index, CONF_FREQUENCY],
            )
    return config


EQUALIZER_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_SAMPLE_RATE, default=48000): cv.int_range(
                min=8000, max=48000
            ),
            cv.Optional(CONF_ENABLED, default=True): cv.boolean,
            cv.Required(CONF_FILTERS): cv.All(
                cv.ensure_list(
                    {
                        cv.Required(CONF_FREQUENCY): cv.All(
                            cv.frequency, cv.float_range(min=20)
                        ),
                        # A boost can need a coefficient above 1, which the chip cannot store
                        cv.Required(CONF_GAIN): cv.All(
                            cv.decibel, cv.float_range(min=-24, max=0)
                        ),
                        cv.Optional(CONF_Q, default=1.0): cv.float_range(
                            min=0.3, max=10
                        ),
                    }
                ),
                cv.Length(min=1, max=MAX_FILTERS),
            ),
        }
    ),
    _validate_filter_frequencies,
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(AIC3204),
            cv.Optional(CONF_EQUALIZER): EQUALIZER_SCHEMA,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x18))
)


SET_AUTO_MUTE_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(AIC3204),
        cv.Required(CONF_MODE): cv.templatable(cv.int_range(max=7, min=0)),
    },
    key=CONF_MODE,
)

SET_EQUALIZER_ACTION_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(AIC3204),
        cv.Required(CONF_ENABLED): cv.templatable(cv.boolean),
    },
    key=CONF_ENABLED,
)


automation.register_apply_action(
    "aic3204.set_auto_mute_mode",
    SET_AUTO_MUTE_ACTION_SCHEMA,
    automation.ApplyField(CONF_MODE, "set_auto_mute_mode", cg.uint8),
)

_set_equalizer_builder = automation.apply_action_builder(
    "aic3204.set_equalizer",
    SET_EQUALIZER_ACTION_SCHEMA,
    automation.ApplyField(CONF_ENABLED, "set_equalizer", cg.bool_),
)


@automation.register_action(
    "aic3204.set_equalizer",
    automation.ApplyAction,
    SET_EQUALIZER_ACTION_SCHEMA,
    synchronous=True,
)
async def set_equalizer_to_code(
    config: ConfigType, *args: Any, **kwargs: Any
) -> MockObj:
    if CONF_EQUALIZER not in fv.get_declaring_config(config[CONF_ID], CORE.config):
        raise EsphomeError(
            f"aic3204.set_equalizer: '{config[CONF_ID]}' has no '{CONF_EQUALIZER}'"
        )
    return await _set_equalizer_builder(config, *args, **kwargs)


def _filter_coefficients(
    sample_rate: int, frequency: float, gain: float, q: float
) -> list[int]:
    """Register bytes of a peaking filter (Audio EQ Cookbook).

    The chip calculates (N0 + 2 N1 z^-1 + N2 z^-2) / (1 - 2 D1 z^-1 - D2 z^-2), so D1 and D2 have the opposite sign
    of the cookbook. A coefficient has 24 bits and takes four registers, of which the last is unused.
    """
    amplitude = 10 ** (gain / 40)
    omega = 2 * math.pi * frequency / sample_rate
    alpha = math.sin(omega) / (2 * q)
    a0 = 1 + alpha / amplitude
    n1 = -math.cos(omega) / a0
    coefficients = (
        (1 + alpha * amplitude) / a0,
        n1,
        (1 - alpha * amplitude) / a0,
        -n1,
        (alpha / amplitude - 1) / a0,
    )
    data = bytearray()
    for value in coefficients:
        # 1.0 does not fit: N0 is 1.0 at 0 dB
        fixed = min(round(value * (1 << 23)), (1 << 23) - 1)
        data += fixed.to_bytes(3, "big", signed=True) + b"\0"
    return list(data[:-1])


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    if (equalizer := config.get(CONF_EQUALIZER)) is None:
        return
    cg.add_define("USE_AIC3204_EQUALIZER")
    filters = [
        cg.StructInitializer(
            AIC3204EqualizerFilter,
            ("frequency", conf[CONF_FREQUENCY]),
            ("gain", conf[CONF_GAIN]),
            ("q", conf[CONF_Q]),
            (
                "coefficients",
                cg.ArrayInitializer(
                    *(
                        HexInt(value)
                        for value in _filter_coefficients(
                            equalizer[CONF_SAMPLE_RATE],
                            conf[CONF_FREQUENCY],
                            conf[CONF_GAIN],
                            conf[CONF_Q],
                        )
                    )
                ),
            ),
        )
        for conf in equalizer[CONF_FILTERS]
    ]
    table = cg.shared_progmem_array(
        f"{config[CONF_ID].id}_equalizer",
        AIC3204EqualizerFilter,
        cg.ArrayInitializer(*filters),
    )
    cg.add(var.set_equalizer_filters(table, len(filters)))
    cg.add(var.set_equalizer(equalizer[CONF_ENABLED]))
