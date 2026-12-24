import cmath
from collections.abc import Callable
from dataclasses import dataclass
from fractions import Fraction
import logging
import math

from esphome import automation, pins
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.audio_dac import AudioDac
from esphome.components.const import (
    CONF_MODULATION,
    CONF_VOLUME_MAX_DB,
    CONF_VOLUME_MIN_DB,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_ENABLE_PIN,
    CONF_ID,
    CONF_MODEL,
    CONF_UPDATE_INTERVAL,
    SCHEDULER_DONT_RUN,
)
from esphome.core import ID
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["i2c"]

CONF_ALWAYS_ON = "always_on"
CONF_ANALOG_GAIN = "analog_gain"
CONF_COEFFICIENTS = "coefficients"
CONF_DAC_MODE = "dac_mode"
CONF_DSP_FILTERS = "dsp_filters"
CONF_EQ_MODE = "eq_mode"
CONF_FAULT_OUTPUT = "fault_output"
CONF_IGNORE_ENABLE_PIN_WARNING = "ignore_enable_pin_warning"
CONF_IGNORE_EQ_PROTECTION_CHECKS = "ignore_eq_protection_checks"
CONF_MIXER_MODE = "mixer_mode"
CONF_TAS58XX_ID = "tas58xx_id"
CONF_WHILE_EQ_ON = "while_eq_on"
CONF_WORDS = "words"

DAC_TAS5805M = "tas5805m"
DAC_TAS5825M = "tas5825m"

tas58xx_ns = cg.esphome_ns.namespace("tas58xx")
TAS58xx = tas58xx_ns.class_("TAS58xx", AudioDac, cg.PollingComponent, i2c.I2CDevice)
RawBiquad = tas58xx_ns.struct("RawBiquad")

DacMode = tas58xx_ns.enum("DacMode")
DAC_MODES = DacMode.options("btl", "pbtl", prefix="DAC_MODE_")

MixerMode = tas58xx_ns.enum("MixerMode")
MIXER_MODES = MixerMode.options(
    "stereo", "stereo_inverse", "mono", "left", "right", prefix="MIXER_MODE_"
)

Modulation = tas58xx_ns.enum("Modulation")
MODULATIONS = Modulation.options("bd_mode", "1spw_mode", prefix="MODULATION_")

FAULT_OUTPUT_NONE = "none"

CHANNEL_LEFT = "left"
CHANNEL_RIGHT = "right"
CHANNEL_BOTH = "both"
BIQUAD_VALUE_NAMES = ("b0", "b1", "b2", "a1", "a2")
BIQUADS_PER_CHANNEL = 15  # same as TAS58XX_BIQUADS_PER_CHANNEL in tas58xx.h
# The raw biquad does not apply to that channel; same as NO_BQ in tas58xx.h
NO_BQ = 0xFF
# 5.27 fixed point as the TI tuning software packs it
COEFFICIENT_LIMIT = 16.0
COEFFICIENT_UNIT = (2**31 - 1) / COEFFICIENT_LIMIT
# The DSP reads a word as word / 2^27
WORD_ONE = 1 << 27
WORD_MAX = 0xFFFFFFFF
# Biquads are designed for 96 kHz, the DSP rate with 48 or 96 kHz input. With 44.1 or 88.2 kHz input the DSP runs
# at 88.2 kHz, so every frequency is about 8% lower (TI process flows SLOA263A, SLAA786A)
DESIGN_SAMPLE_RATE = 96000.0
BOOST_LIMIT_DB = 0.1
# dB limit for pass filter that blocks 0 Hz or the top of the band
PASS_FILTER_LIMIT_DB = -60.0
# The b terms of a pass filter add up to 0 at the end it blocks; rounding to words can leave up to this
PASS_FILTER_ROUNDING = 4 / WORD_ONE
# dB limit for a cut at 0 Hz or the top of the band that turning EQ off would remove, as a shelf makes
END_CUT_LIMIT_DB = -6.0


@dataclass(frozen=True)
class Model:
    """Limits of one model. The C++ side of a model is its ModelInfo constant."""

    model_info: MockObj
    analog_gain_min_db: float
    volume_min_db: float
    volume_max_db: float
    default_address: int
    # Pins that can report FAULTZ: name -> pin number n, selected at 0x61 + n (ModelInfo::fault_output_pins)
    fault_outputs: dict[str, int]
    default_fault_output: str


MODELS: dict[str, Model] = {
    DAC_TAS5805M: Model(
        model_info=tas58xx_ns.TAS5805M_MODEL,
        analog_gain_min_db=-15.5,
        volume_min_db=-103.0,
        volume_max_db=24.0,
        default_address=0x2D,
        fault_outputs={"adr": 0},
        default_fault_output="adr",
    ),
    DAC_TAS5825M: Model(
        model_info=tas58xx_ns.TAS5825M_MODEL,
        analog_gain_min_db=-15.5,
        volume_min_db=-103.0,
        volume_max_db=24.0,
        default_address=0x4C,
        fault_outputs={"gpio0": 0, "gpio1": 1, "gpio2": 2},
        default_fault_output="gpio1",
    ),
}


def _analog_gain_validator(model: Model):
    range_validator = cv.All(
        cv.decibel, cv.float_range(min=model.analog_gain_min_db, max=0.0)
    )

    def validator(value: float) -> float:
        value = range_validator(value)
        if value * 2 != int(value * 2):
            raise cv.Invalid("analog_gain must be a multiple of 0.5 dB")
        return value

    return validator


def _five_values(key: str, validator: Callable) -> Callable:
    def length(value: list) -> list:
        if len(value) != len(BIQUAD_VALUE_NAMES):
            raise cv.Invalid(f"{key} must have exactly 5 values: b0 b1 b2 a1 a2")
        return value

    return cv.All(cv.ensure_list(validator), length)


_RAW_BIQUAD_ENTRY = cv.Schema(
    {
        cv.Optional(CONF_COEFFICIENTS): _five_values(
            CONF_COEFFICIENTS,
            cv.float_range(min=-COEFFICIENT_LIMIT, max=COEFFICIENT_LIMIT),
        ),
        cv.Optional(CONF_WORDS): _five_values(
            CONF_WORDS, cv.int_range(min=0, max=WORD_MAX)
        ),
        cv.Optional(CONF_CHANNEL): cv.one_of(
            CHANNEL_LEFT, CHANNEL_RIGHT, CHANNEL_BOTH, lower=True
        ),
    }
)
RAW_BIQUAD_SCHEMA = cv.All(
    _RAW_BIQUAD_ENTRY, cv.has_exactly_one_key(CONF_COEFFICIENTS, CONF_WORDS)
)
# The EQ mode switch turns these off, so a pass filter needs the override
WHILE_EQ_ON_SCHEMA = cv.All(
    _RAW_BIQUAD_ENTRY.extend(
        {cv.Optional(CONF_IGNORE_EQ_PROTECTION_CHECKS, default=False): cv.boolean}
    ),
    cv.has_exactly_one_key(CONF_COEFFICIENTS, CONF_WORDS),
)

DSP_FILTERS_SCHEMA: cv.Schema = cv.Schema(
    {
        cv.Optional(CONF_ALWAYS_ON): cv.ensure_list(RAW_BIQUAD_SCHEMA),
        cv.Optional(CONF_WHILE_EQ_ON): cv.ensure_list(WHILE_EQ_ON_SCHEMA),
    }
)


def pack_coefficient(value: float) -> int:
    """One coefficient as the DSP's 32-bit word"""
    scaled = value * COEFFICIENT_UNIT
    word = math.floor(abs(scaled) + 0.5)
    return (word if scaled >= 0 else -word) & WORD_MAX


def decode_word(word: int) -> float:
    return (word - (1 << 32) if word & 0x80000000 else word) / WORD_ONE


def raw_biquad_words(entry: ConfigType) -> list[int]:
    """Raw biquads as packed coefficients, or the words as given"""
    if CONF_WORDS in entry:
        return list(entry[CONF_WORDS])
    return [pack_coefficient(value) for value in entry[CONF_COEFFICIENTS]]


def _phi_terms(
    x0: Fraction, x1: Fraction, x2: Fraction
) -> tuple[Fraction, Fraction, Fraction]:
    """|x0 + x1 z^-1 + x2 z^-2|^2 on the unit circle as k0 + k1 phi + k2 phi^2, phi = sin^2(w / 2)"""
    return ((x0 + x1 + x2) ** 2, -4 * (x0 * x1 + x1 * x2 + 4 * x0 * x2), 16 * x0 * x2)


def _stationary_points(
    n: tuple[Fraction, Fraction, Fraction], d: tuple[Fraction, Fraction, Fraction]
) -> list[float]:
    """Values of phi where (N / D)' = 0: N'D - ND' is a quadratic, as the phi^3 terms cancel"""
    p2 = n[2] * d[1] - n[1] * d[2]
    p1 = 2 * (n[2] * d[0] - n[0] * d[2])
    p0 = n[1] * d[0] - n[0] * d[1]
    if p2 != 0 and p1 * p1 >= 4 * p2 * p0:
        # Roots as q / p2 and p0 / q: no cancellation
        q = -(p1 + math.copysign(math.sqrt(p1 * p1 - 4 * p2 * p0), p1)) / 2
        return [q / p2] + ([p0 / q] if q != 0 else [])
    if p2 == 0 and p1 != 0:
        return [float(-p0 / p1)]
    return []


def peak_gain(values: list[float]) -> tuple[float, float]:
    """Peak gain in dB of a stable biquad (TI signs) from 0 Hz to Nyquist at 96 kHz, and its frequency"""
    b0, b1, b2, a1, a2 = values
    # |H|^2 = N(phi) / D(phi), phi = sin^2(w / 2), peaks at a band end or a stationary point. Exact terms: in
    # floats they cancel near a narrow peak and move the stationary point off it
    e0, e1, e2, f1, f2 = (Fraction(value) for value in values)
    # TI signs: the denominator is 1 - a1 z^-1 - a2 z^-2
    n = _phi_terms(e0, e1, e2)
    d = _phi_terms(Fraction(1), -f1, -f2)
    angles = [0.0, math.pi]
    angles.extend(
        2 * math.asin(math.sqrt(phi))
        for phi in _stationary_points(n, d)
        if 0 <= phi <= 1
    )

    def gain_squared(w: float) -> float:
        # On the unit circle, not from N / D, which loses precision near Nyquist
        z1 = cmath.exp(-1j * w)
        numerator = abs(b0 + b1 * z1 + b2 * z1 * z1) ** 2
        return numerator / abs(1 - a1 * z1 - a2 * z1 * z1) ** 2

    w = max(angles, key=gain_squared)
    gain = gain_squared(w)
    peak_db = 10 * math.log10(gain) if gain > 0 else -math.inf
    return peak_db, w * DESIGN_SAMPLE_RATE / (2 * math.pi)


def _end_gains_db(values: list[float]) -> list[tuple[float, str]]:
    """Gain in dB at 0 Hz and at 48 kHz, as (gain in dB, frequency)"""
    b0, b1, b2, a1, a2 = values
    gains = []
    # z = 1 at 0 Hz, z = -1 at 48 kHz (half the 96 kHz design rate)
    for frequency, numerator, denominator in (
        ("0 Hz", b0 + b1 + b2, 1 - a1 - a2),
        ("48 kHz", b0 - b1 + b2, 1 + a1 - a2),
    ):
        gain = abs(numerator / denominator)
        gains.append((20 * math.log10(gain) if gain > 0 else -math.inf, frequency))
    return gains


def pass_filter_type(values: list[float]) -> str | None:
    """high-pass if the biquad blocks 0 Hz, low-pass if it blocks 48 kHz, band-pass if both; else None"""
    b0, b1, b2, _, _ = values
    sums = (b0 + b1 + b2, b0 - b1 + b2)
    blocks_0_hz, blocks_48_khz = (
        gain_db < PASS_FILTER_LIMIT_DB
        or (abs(b_sum) <= PASS_FILTER_ROUNDING and gain_db < END_CUT_LIMIT_DB)
        for b_sum, (gain_db, _) in zip(sums, _end_gains_db(values), strict=True)
    )
    if blocks_0_hz:
        return "band-pass" if blocks_48_khz else "high-pass"
    return "low-pass" if blocks_48_khz else None


def end_cut_gain(values: list[float]) -> tuple[float, str] | None:
    """Check for a shelf that cuts 0 Hz or 48 kHz by more than 6 dB, short of a pass filter:
    return (gain in dB, frequency); else None."""
    for gain_db, frequency in _end_gains_db(values):
        if PASS_FILTER_LIMIT_DB <= gain_db < END_CUT_LIMIT_DB:
            return gain_db, frequency
    return None


def _check_protection(
    entry: ConfigType, values: list[float], number: int, path: list[str | int]
) -> None:
    """For a while_eq_on entry: error on a pass filter, unless ignore_eq_protection_checks: true.
    Warn when that override is used, and when it is set on an entry that needs no override.
    Warn on a shelf that cuts 0 Hz or 48 kHz by more than 6 dB."""
    ignore = entry[CONF_IGNORE_EQ_PROTECTION_CHECKS]
    prefix = f"{CONF_WHILE_EQ_ON}: entry {number} ({entry[CONF_CHANNEL]}): "
    if (filter_type := pass_filter_type(values)) is None:
        if ignore:
            _LOGGER.warning(
                "%s%s has no effect here; it should be removed",
                prefix,
                CONF_IGNORE_EQ_PROTECTION_CHECKS,
            )
        if (cut := end_cut_gain(values)) is not None:
            gain_db, frequency = cut
            _LOGGER.warning(
                "%sa filter that cuts %s by %.0f dB: turning EQ off raises the level there by %.0f dB",
                prefix,
                frequency,
                -gain_db,
                -gain_db,
            )
        return
    if not ignore:
        raise cv.Invalid(
            f"{CONF_WHILE_EQ_ON}: entry {number} is a {filter_type} filter, which may protect your speaker. "
            f"Turning EQ off would remove it. Moving it to {CONF_ALWAYS_ON} is recommended. If it is definitely "
            f"required here, set {CONF_IGNORE_EQ_PROTECTION_CHECKS}: true",
            path,
        )
    _LOGGER.warning(
        "%sa pass filter is allowed by ignore_eq_protection_checks: true; turning EQ off removes the filter "
        "and potentially exposes driver to damage",
        prefix,
    )


def _validate_raw_biquad(
    entry: ConfigType, number: int, path: list[str | int], pbtl: bool, key: str
) -> None:
    # Checked on the words the DSP runs; sets channel to both when the filter does not boost
    values = [decode_word(word) for word in raw_biquad_words(entry)]
    b0, b1, b2, a1, a2 = values
    if b0 == 0 and b1 == 0 and b2 == 0:
        raise cv.Invalid(
            f"Raw biquad {number} has b0, b1 and b2 all 0, which silences its channel",
            path,
        )
    # TI signs a1 = -A1, a2 = -A2: stable when |a2| < 1 and |a1| < 1 - a2
    if not (abs(a2) < 1 and abs(a1) < 1 - a2):
        raise cv.Invalid(
            f"Raw biquad {number} is unstable: check that a1 and a2 use the TI sign convention",
            path,
        )
    if CONF_CHANNEL not in entry:
        peak_db, peak_hz = peak_gain(values)
        if peak_db > BOOST_LIMIT_DB:
            # PBTL outputs the left channel only
            channels = CHANNEL_LEFT if pbtl else f"{CHANNEL_LEFT} or {CHANNEL_RIGHT}"
            raise cv.Invalid(
                f"Raw biquad {number} has no channel: channel required on a filter that "
                f"boosts (up to +{peak_db:.1f} dB at {peak_hz:.0f} Hz); on both channels a boost meant for one "
                f"speaker could damage another; set channel: {channels} (or both, if the boost is meant for "
                "every speaker)",
                path,
            )
        entry[CONF_CHANNEL] = CHANNEL_BOTH
    if key == CONF_WHILE_EQ_ON:
        _check_protection(entry, values, number, path)


def raw_biquad_bqs(biquads: list[ConfigType], pbtl: bool) -> list[tuple[int, int]]:
    """Left and right biquad of each entry, in YAML order; NO_BQ where it does not apply."""
    bqs = []
    left = right = 0
    for entry in biquads:
        channel = entry[CONF_CHANNEL]
        left_bq = right_bq = NO_BQ
        if channel in (CHANNEL_LEFT, CHANNEL_BOTH):
            left_bq, left = left, left + 1
        # PBTL outputs the left channel only
        if channel == CHANNEL_RIGHT or (channel == CHANNEL_BOTH and not pbtl):
            right_bq, right = right, right + 1
        bqs.append((left_bq, right_bq))
    return bqs


def raw_biquad_counts(bqs: list[tuple[int, int]]) -> tuple[int, int]:
    """DSP biquads used on the left and right channel"""
    return tuple(sum(bq[side] != NO_BQ for bq in bqs) for side in (0, 1))


def raw_biquad_lists(config: ConfigType) -> dict[str, list[ConfigType]]:
    """The raw biquad entries of each list under dsp_filters, always_on first"""
    filters = config.get(CONF_DSP_FILTERS, {})
    return {key: filters.get(key, []) for key in (CONF_ALWAYS_ON, CONF_WHILE_EQ_ON)}


def raw_biquads(config: ConfigType) -> list[ConfigType]:
    """The raw biquad entries in DSP order: always_on, then while_eq_on, each in YAML order"""
    return [entry for entries in raw_biquad_lists(config).values() for entry in entries]


def validate_raw_biquads(config: ConfigType) -> None:
    pbtl = config[CONF_DAC_MODE] == "pbtl"
    for key, entries in raw_biquad_lists(config).items():
        for index, entry in enumerate(entries):
            path = [CONF_DSP_FILTERS, key, index]
            _validate_raw_biquad(entry, index + 1, path, pbtl, key)
            if pbtl and entry[CONF_CHANNEL] == CHANNEL_RIGHT:
                raise cv.Invalid(
                    f"Channel '{CHANNEL_RIGHT}' is not available with {CONF_DAC_MODE} 'pbtl'; PBTL outputs the "
                    "left channel",
                    path + [CONF_CHANNEL],
                )
    bqs = raw_biquad_bqs(raw_biquads(config), pbtl)
    for channel, count in zip(
        (CHANNEL_LEFT, CHANNEL_RIGHT), raw_biquad_counts(bqs), strict=True
    ):
        if count > BIQUADS_PER_CHANNEL:
            raise cv.Invalid(
                f"{channel} channel has {count} raw biquads; the maximum is {BIQUADS_PER_CHANNEL}",
                [CONF_DSP_FILTERS],
            )


def _model_schema(model: Model) -> cv.Schema:
    volume_validator = cv.All(
        cv.decibel,
        cv.float_range(min=model.volume_min_db, max=model.volume_max_db),
    )
    return (
        cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(TAS58xx),
                cv.Optional(CONF_ENABLE_PIN): pins.gpio_output_pin_schema,
                cv.Optional(CONF_IGNORE_ENABLE_PIN_WARNING, default=False): cv.boolean,
                cv.Optional(
                    CONF_ANALOG_GAIN, default=model.analog_gain_min_db
                ): _analog_gain_validator(model),
                cv.Optional(CONF_DAC_MODE, default="btl"): cv.enum(
                    DAC_MODES, lower=True
                ),
                cv.Optional(
                    CONF_FAULT_OUTPUT, default=model.default_fault_output
                ): cv.one_of(FAULT_OUTPUT_NONE, *model.fault_outputs, lower=True),
                cv.Optional(CONF_MIXER_MODE, default="stereo"): cv.enum(
                    MIXER_MODES, lower=True
                ),
                cv.Optional(CONF_MODULATION, default="bd_mode"): cv.enum(
                    MODULATIONS, lower=True
                ),
                cv.Optional(
                    CONF_VOLUME_MIN_DB, default=model.volume_min_db
                ): volume_validator,
                cv.Optional(
                    CONF_VOLUME_MAX_DB, default=model.volume_max_db
                ): volume_validator,
                cv.Optional(CONF_DSP_FILTERS): cv.All(
                    cv.only_on_esp32, DSP_FILTERS_SCHEMA
                ),
            }
        )
        .extend(cv.polling_component_schema("1s"))
        .extend(i2c.i2c_device_schema(model.default_address))
    )


def _validate_config(config: ConfigType) -> ConfigType:
    if config[CONF_VOLUME_MIN_DB] >= config[CONF_VOLUME_MAX_DB]:
        raise cv.Invalid(f"{CONF_VOLUME_MIN_DB} must be less than {CONF_VOLUME_MAX_DB}")
    if config[CONF_DAC_MODE] == "pbtl" and config[CONF_MIXER_MODE] in (
        "stereo",
        "stereo_inverse",
    ):
        raise cv.Invalid(
            f"{CONF_DAC_MODE} 'pbtl' drives a single speaker; use {CONF_MIXER_MODE} 'mono', 'left' or 'right'"
        )
    if CONF_ENABLE_PIN in config:
        if config[CONF_IGNORE_ENABLE_PIN_WARNING]:
            raise cv.Invalid(
                f"{CONF_IGNORE_ENABLE_PIN_WARNING} only applies when {CONF_ENABLE_PIN} is not set"
            )
    elif not config[CONF_IGNORE_ENABLE_PIN_WARNING]:
        # Without PDN high the device does not answer on I2C, and setup only reports an I2C failure
        _LOGGER.warning(
            "%s: %s not configured - if PDN (power down) is not hardwired high then add %s. "
            "Set %s: true to hide this warning",
            config[CONF_ID],
            CONF_ENABLE_PIN,
            CONF_ENABLE_PIN,
            CONF_IGNORE_ENABLE_PIN_WARNING,
        )
    validate_raw_biquads(config)
    return config


def _check_update_interval(config: ConfigType) -> ConfigType:
    # update() is needed to retry a failed EQ write
    if (
        raw_biquads(config)
        and config[CONF_UPDATE_INTERVAL].total_milliseconds == SCHEDULER_DONT_RUN
    ):
        raise cv.Invalid(
            f"{CONF_UPDATE_INTERVAL}: never is not allowed with DSP filters; set a valid {CONF_UPDATE_INTERVAL}",
            path=[CONF_UPDATE_INTERVAL],
        )
    return config


def eq_mode_switch_count(dac_id: ID) -> int:
    """Number of eq_mode switches of the DAC (final validation)"""
    return sum(
        CONF_EQ_MODE in entry
        for entry in fv.platform_entries(
            domain="switch", platform=DOMAIN, match={CONF_TAS58XX_ID: dac_id}
        )
    )


def _final_validate(config: ConfigType) -> None:
    if raw_biquad_lists(config)[CONF_WHILE_EQ_ON] and not eq_mode_switch_count(
        config[CONF_ID]
    ):
        raise cv.Invalid(
            f"{CONF_WHILE_EQ_ON} needs a tas58xx {CONF_EQ_MODE} switch; without one these filters are always "
            f"active: move them to {CONF_ALWAYS_ON}, or add {CONF_EQ_MODE} switch",
            [CONF_DSP_FILTERS, CONF_WHILE_EQ_ON],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {name: _model_schema(model) for name, model in MODELS.items()},
        key=CONF_MODEL,
        lower=True,
    ),
    _validate_config,
    _check_update_interval,
)


TAS58XX_ACTION_SCHEMA = maybe_simple_id({cv.GenerateID(): cv.use_id(TAS58xx)})

for _name, _call in (
    ("tas58xx.activate", "activate()"),
    ("tas58xx.deactivate", "deactivate()"),
):
    automation.register_apply_action(
        _name, TAS58XX_ACTION_SCHEMA, automation.ApplyCall(_call)
    )


async def to_code(config: ConfigType) -> None:
    model = MODELS[config[CONF_MODEL]]
    cg.add_define(f"USE_TAS58XX_{config[CONF_MODEL].upper()}")
    var = await i2c.new_i2c_component(config, cg.RawExpression(f"&{model.model_info}"))

    cg.add(var.set_analog_gain(config[CONF_ANALOG_GAIN]))
    cg.add(var.set_dac_mode(config[CONF_DAC_MODE]))
    if (fault_output := config[CONF_FAULT_OUTPUT]) != FAULT_OUTPUT_NONE:
        cg.add(var.set_fault_output(model.fault_outputs[fault_output]))
    cg.add(var.set_mixer_mode(config[CONF_MIXER_MODE]))
    cg.add(var.set_modulation(config[CONF_MODULATION]))
    cg.add(var.set_volume_min_db(config[CONF_VOLUME_MIN_DB]))
    cg.add(var.set_volume_max_db(config[CONF_VOLUME_MAX_DB]))
    await cg.add_pin(var.set_enable_pin, config.get(CONF_ENABLE_PIN))

    if not (biquads := raw_biquads(config)):
        return
    always_on = len(raw_biquad_lists(config)[CONF_ALWAYS_ON])
    cg.add_define("USE_TAS58XX_DSP_FILTERS")
    bqs = raw_biquad_bqs(biquads, config[CONF_DAC_MODE] == "pbtl")
    rows = []
    for index, (entry, bq) in enumerate(zip(biquads, bqs, strict=True)):
        words = cg.ArrayInitializer(
            *(cg.RawExpression(f"0x{word:08X}") for word in raw_biquad_words(entry))
        )
        rows.append(
            cg.StructInitializer(
                RawBiquad,
                ("words", words),
                ("bq", cg.ArrayInitializer(*bq)),
                ("always_on", index < always_on),
            )
        )
    table_id = cg.unique_global_id(f"{config[CONF_ID].id}_raw_biquads", RawBiquad)
    table = cg.static_const_array(table_id, cg.ArrayInitializer(*rows))
    cg.add(var.set_raw_biquads(table))
    # DSP biquads used per channel, and how many are always on
    always_on_count = sum(raw_biquad_counts(bqs[:always_on]))
    cg.add(var.set_raw_biquad_counts(*raw_biquad_counts(bqs), always_on_count))
