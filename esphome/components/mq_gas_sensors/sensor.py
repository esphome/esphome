"""``mq_gas_sensors`` - ESPHome sensor platform for MQ gas sensors.

One entry configures one MQ sensor (MQ-2 ... MQ-309A, see ``coefficients.py``).
The analog signal comes either from an existing voltage sampler (``voltage:``,
e.g. an ``adc`` sensor) or from a pin that this component owns (``pin:``, which
creates a hidden internal ``adc`` sensor with the requested attenuation).
"""

import logging
import math
from typing import Any

from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import sensor, text_sensor, voltage_sampler
from esphome.components.adc import ATTENUATION_MODES, DOMAIN as ADC_DOMAIN
from esphome.components.const import CONF_SAMPLE_INTERVAL
from esphome.components.esp32 import VARIANT_ESP32S31, get_esp32_variant
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACCURACY_DECIMALS,
    CONF_ATTENUATION,
    CONF_CALIBRATION,
    CONF_DELAY,
    CONF_DURATION,
    CONF_HUMIDITY,
    CONF_ID,
    CONF_INTERNAL,
    CONF_NAME,
    CONF_NUMBER,
    CONF_PIN,
    CONF_PLATFORM,
    CONF_RAW,
    CONF_RESOLUTION,
    CONF_SAMPLE_RATE,
    CONF_TEMPERATURE,
    CONF_UPDATE_INTERVAL,
    CONF_VOLTAGE,
    CONF_VOLTAGE_DIVIDER,
    CONF_WARMUP_TIME,
    ENTITY_CATEGORY_DIAGNOSTIC,
    SCHEDULER_DONT_RUN,
    STATE_CLASS_MEASUREMENT,
    UNIT_PARTS_PER_MILLION,
    UNIT_VOLT,
)
from esphome.core import CORE, ID, Lambda, TimePeriod
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.helpers import fnv1_hash
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

from . import (
    ADC_LIMIT_MARGIN_V,
    CONF_ADC_ATTENUATION,
    CONF_ADC_INPUT_MAX,
    CONF_ADC_PIN_MAX,
    CONF_ADC_SAMPLES,
    CONF_CLEAN_AIR_DELTA,
    CONF_COEFFICIENT_A,
    CONF_COEFFICIENT_B,
    CONF_CORRECTION_CLAMP,
    CONF_CORRECTION_FACTOR,
    CONF_CORRECTION_MODE,
    CONF_CORRECTION_SENSOR,
    CONF_CURVE,
    CONF_GAS,
    CONF_LOG_PPM,
    CONF_LOG_SENSOR,
    CONF_MAX_PPM,
    CONF_MIN_PPM,
    CONF_PERSIST,
    CONF_R0,
    CONF_R0_SENSOR,
    CONF_R1,
    CONF_R2,
    CONF_RATIO_IN_CLEAN_AIR,
    CONF_RATIO_MODE,
    CONF_RATIO_SENSOR,
    CONF_REGRESSION_METHOD,
    CONF_RL,
    CONF_RS_SENSOR,
    CONF_SAMPLE_COUNT,
    CONF_SENSOR_TYPE,
    CONF_SOURCE_TIMEOUT,
    CONF_VCC,
    CONF_VOLTAGE_MULTIPLIER,
    CONF_VOLTAGE_SENSOR,
    CORRECTION_CLAMPS,
    CORRECTION_MODES,
    ESP32_ADC_INPUT_MAX_V,
    ESP32_ADC_PIN_MAX_V,
    ESP8266_ADC_INPUT_MAX_V,
    RATIO_MODES,
    REGRESSION_METHODS,
    MQGasSensor,
    esp32_attenuation_input_max,
    esp32_attenuation_range_is_known,
)
from .coefficients import (
    CURVE_STANDARD,
    CURVES,
    SENSOR_TYPES,
    ResolvedSensor,
    corrected_types,
    correction_range,
    label_for,
    normalize_gas,
    normalize_type,
    requires_coefficients,
    resolve_sensor,
    sensor_types,
)

_LOGGER = logging.getLogger(__name__)


def _auto_load(config: ConfigType | None) -> list[str]:
    """Load every platform the configuration actually uses.

    ``adc`` is only needed for a ``pin:`` source, where the internal sampler is
    built, and ``text_sensor`` only for the ``log_sensor:`` mirror, whose C++ code
    is compiled in behind ``USE_MQ_GAS_SENSORS_LOG_SENSOR``.
    """
    loaded = ["sensor", "voltage_sampler"]
    if config is not None:
        if CONF_PIN in config:
            loaded.append("adc")
        if config.get(CONF_LOG_SENSOR) is not None:
            loaded.append("text_sensor")
    return loaded


AUTO_LOAD = _auto_load

#: Attenuation of the internal ADC of a ``pin:`` configuration when
#: ``adc_attenuation:`` is not written: the widest range, which is also what the
#: divider guard measures against.
DEFAULT_ADC_ATTENUATION = "12db"

#: The ESP32-S31 ADC supports a single attenuation level, so the widest range of
#: the other ESP32 variants is not available there.
_ESP32_S31_ATTENUATION = "0db"

MIN_SAMPLE_INTERVAL_MS = 16

MAX_SAMPLE_COUNT = 16

#: Emitted when the calibration code (and so the persisted R0) is needed.
CALIBRATION_DEFINE = "USE_MQ_GAS_SENSORS_CALIBRATION"

#: At most this many analog-to-digital conversions per reading once the internal
#: ADC's own averaging is multiplied in: every ``sample()`` of an owned ``adc``
#: runs its whole ``adc_samples:`` burst inside the same loop pass as the reading.
MAX_CONVERSIONS_PER_READING = 64

#: Longest blocking burst of conversions for one reading (ms). A sampler whose
#: conversion time is known from its configuration is limited by this instead of a
#: count: the ``sample_count:`` conversions of a reading run back to back inside one
#: pass of the main loop, and the rest of the firmware waits for all of them.
MAX_BURST_TIME_MS = 250

#: Platform name of the ADS1115 sensor, whose conversion time is known here.
ADS1115_DOMAIN = "ads1115"

#: Blocking time of one conversion of an ADS1115 in single-shot mode, from the
#: delays its component waits for: resolution -> sample rate -> milliseconds.
_ADS1115_CONVERSION_MS = {
    "16_BITS": {
        "8": 126,
        "16": 63,
        "32": 32,
        "64": 17,
        "128": 9,
        "250": 5,
        "475": 3,
        "860": 2,
    },
    "12_BITS": {
        "8": 9,
        "16": 5,
        "32": 3,
        "64": 2,
        "128": 2,
        "250": 1,
        "475": 1,
        "860": 1,
    },
}


def validate_sensor_type(value: str) -> str:
    key = normalize_type(value)
    if key not in SENSOR_TYPES:
        raise cv.Invalid(
            f"'{value}' is not a supported MQ sensor type, expected one of: "
            f"{', '.join(sensor_types())}"
        )
    return key


def validate_gas(value: str) -> str:
    if not (gas := normalize_gas(value)):
        raise cv.Invalid(
            "gas must not be empty - omit it to use the default gas of the type"
        )
    return gas


def validate_finite(value: float) -> float:
    """Reject a non-finite number, which the firmware cannot evaluate.

    ``clamp_a()`` / ``clamp_b()`` turn a non-finite coefficient into 0, which
    drops the curve without a word, and a non-finite correction factor makes
    every ratio unknown.
    """
    if not math.isfinite(value):
        raise cv.Invalid(f"must be a finite number, got {value}")
    return value


#: Floats the firmware can evaluate. ``positive_not_null_float`` already rejects
#: NaN but accepts infinity, which turns every derived value into zero or infinity.
positive_finite_float = cv.All(cv.positive_not_null_float, validate_finite)
finite_float = cv.All(cv.float_, validate_finite)


#: Private key under which the configuration of the generated, internal ``adc``
#: sensor is kept. It has to live inside the validated config (and not in
#: ``CORE.data``) so that ESPHome's ID pass sees the declared component ID.
_KEY_GENERATED_ADC = "_generated_adc"


def _default_adc_attenuation() -> str:
    """Attenuation of the owned ADC when ``adc_attenuation:`` is not written."""
    if CORE.is_esp32 and get_esp32_variant() == VARIANT_ESP32S31:
        return _ESP32_S31_ATTENUATION
    return DEFAULT_ADC_ATTENUATION


def _build_internal_adc(config: ConfigType) -> ConfigType:
    """Validate the hidden ``adc`` entry of a ``pin:`` configuration.

    The ADC platform's own schema is used, so `pin:` accepts exactly what a
    ``sensor: - platform: adc`` entry accepts (pin validation, attenuation,
    multisampling, ...). It has to run during config validation - not in
    ``to_code()`` - because ESPHome's validators rely on the config path context,
    which only exists while validating.
    """
    from esphome.components.adc import sensor as adc_sensor

    # A suffix a YAML id is unlikely to use: the generated id must not collide with
    # one the user wrote, which would read as an "ID ... redefined" error. Without an
    # explicit `id:` on the parent, ESPHome assigns the automatic id only after this
    # validation, so naming the hidden sensor from it would give every owned pin the
    # same "None_internal_adc" - leave the id (and the name it would build) out.
    adc_config: ConfigType = {
        CONF_PIN: config[CONF_PIN],
        CONF_INTERNAL: True,
        CONF_RAW: False,
        adc_sensor.CONF_SAMPLING_MODE: "avg",
        CONF_UPDATE_INTERVAL: "never",
    }
    if (parent_id := config.get(CONF_ID)) is not None and parent_id.id is not None:
        adc_id = f"{parent_id.id}_internal_adc"
        adc_config[CONF_ID] = adc_id
        adc_config[CONF_NAME] = f"{adc_id} voltage"
    else:
        # The parent has no explicit id, so ESPHome assigns it after this
        # validation and any id built here would collide. The name is unique per
        # entity and is what the hidden ADC can be told apart by.
        adc_config[CONF_NAME] = f"{config[CONF_NAME]} voltage"
    if (samples := config.get(CONF_ADC_SAMPLES)) is not None:
        adc_config[adc_sensor.CONF_SAMPLES] = samples
    if (attenuation := config.get(CONF_ADC_ATTENUATION)) is not None:
        adc_config[CONF_ATTENUATION] = attenuation
    elif CORE.is_esp32:
        # The owned ADC of an ESP32 keeps the widest range unless the YAML asks
        # for another one - the same default the divider guard assumes.
        adc_config[CONF_ATTENUATION] = _default_adc_attenuation()

    return adc_sensor.CONFIG_SCHEMA(adc_config)


DIVIDER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_R1): positive_finite_float,
        cv.Required(CONF_R2): positive_finite_float,
    }
)


def _effective_rl(config: ConfigType, rl: float) -> float:
    """RL seen by the sensor element: the module's load resistor with the divider.

    A passive divider across the analog output draws current through the module's
    own load resistor, so the resistance the element actually works into is lower.
    ``rl:`` stays the physical resistor; ``voltage_multiplier:`` alone does not
    describe the divider, so the declared value is then used as it is.
    """
    divider = config.get(CONF_VOLTAGE_DIVIDER)
    if divider is None:
        return rl
    kohm = divider[CONF_R1] + divider[CONF_R2]
    return rl * kohm / (rl + kohm)


def _voltage_multiplier(config: ConfigType) -> float:
    """Inverse of the divider ratio, derived from the wiring if possible.

    ``voltage_divider: {r1: 10.0, r2: 20.0}`` (kOhm, r1 in series with the sensor
    output, r2 to ground) documents the hardware and yields ``(r1 + r2) / r2`` =
    1.5 for the recommended 10k/20k.  ``voltage_multiplier:`` stays available as
    the low-level escape hatch; it also covers a directly connected sensor (1.0) or
    a sampler with a wider input range, e.g. an ADS1115.
    """
    divider = config.get(CONF_VOLTAGE_DIVIDER)
    if divider is not None:
        return (divider[CONF_R1] + divider[CONF_R2]) / divider[CONF_R2]
    return float(config.get(CONF_VOLTAGE_MULTIPLIER, 1.0))


def _preference_key(
    vcc: float,
    multiplier: float,
    rl: float,
    ratio_in_clean_air: float,
    *,
    sensor_type: str,
    sampler: str,
    correction_mode: str,
) -> int:
    """Identity of the wiring a stored R0 was measured with.

    A calibration derives ``R0 = RS / ratio_in_clean_air`` from a clean-air
    reading, so a value kept in flash only describes the sensor while the supply,
    the scaling, the load resistor, the clean-air ratio and the compensation stay
    the same. The sensor type and the sampler it reads from are part of the key
    too, so swapping the sensor or rewiring a ``voltage:`` source cannot restore a
    reference that belongs to different hardware.
    """
    return fnv1_hash(
        f"{sensor_type}:{sampler}:{correction_mode}:"
        f"{vcc:g}:{multiplier:g}:{rl:g}:{ratio_in_clean_air:g}"
    )


#: Settings that select which analog input is read and how it is scaled. Only these
#: (and references to other components) go into the identity of a sampler. It is an
#: include list on purpose: an option a later release adds to ``adc``, ``i2c`` or a
#: hub, filled in with its default, must not change the key and discard a stored R0.
_SAMPLER_HARDWARE_KEYS = frozenset(
    {
        "platform",
        "pin",
        "number",
        "channel",
        "multiplexer",
        "gain",
        "attenuation",
        "reference_voltage",
        "diff_mode",
        "address",
        "sda",
        "scl",
        "cs_pin",
        "clk_pin",
        "miso_pin",
        "mosi_pin",
        "pin_s0",
        "pin_s1",
        "pin_s2",
        "pin_s3",
    }
)


#: Settings that say which input of its component a sampler reads.
_SAMPLER_INPUT_KEYS = frozenset({"pin", "number", "channel", "multiplexer"})


#: Voltage samplers with a single input, which therefore have no such setting.
_SINGLE_INPUT_SAMPLERS = frozenset({"mcp3221", "waveshare_io_ch32v003"})


def _is_reference(value: Any) -> bool:
    """True for the ID of another component, as opposed to the ID a block declares."""
    return isinstance(value, ID) and not value.is_declaration


def _declaring_blocks(id_: Any) -> list[ConfigType]:
    """The configuration blocks around the declaration of ``id_``, outermost first.

    More than one for a nested declaration: a channel of an I2C multiplexer sits in
    the block that has the address of the multiplexer.
    """
    config = CORE.config
    try:
        path = config.get_path_for_id(id_)
        nodes = [config.get_config_for_path(path[:end]) for end in range(1, len(path))]
    except (AttributeError, IndexError, KeyError, TypeError):
        return []
    return [node for node in nodes if isinstance(node, dict)]


def _canonical(value: Any, seen: frozenset[str] = frozenset()) -> str:
    """Stable text of the hardware settings in a configuration value.

    A reference to another component (an ``ads1115_id:``, an ``i2c_id:``) stands for
    the hardware settings that component was declared with, so the address of a hub or
    the pins of a bus are part of what a sampler is, and the name of the ID is not.
    Empty for what has no such setting.
    """
    if isinstance(value, dict):
        parts = []
        for key, item in sorted(value.items(), key=lambda kv: str(kv[0])):
            if (key in _SAMPLER_HARDWARE_KEYS or _is_reference(item)) and (
                text := _canonical(item, seen)
            ):
                parts.append(f"{key}={text}")
        return "{" + ",".join(parts) + "}" if parts else ""
    if isinstance(value, (list, tuple)):
        return "[" + ",".join(_canonical(item, seen) for item in value) + "]"
    if _is_reference(value):
        blocks = [] if value.id in seen else _declaring_blocks(value)
        if not blocks:
            return str(value.id)
        return "".join(_canonical(block, seen | {value.id}) for block in blocks)
    return str(value)


def _sampler_identity(config: ConfigType) -> str:
    """Name the hardware input the sensor reads, for the persistence key.

    An own ``pin:`` is the input. A ``voltage:`` source is identified by its
    hardware settings and by those of the components it refers to, not only by its
    ID: moving a named ``adc`` to another pin or an ``ads1115`` hub to another
    address keeps the ID, but the reference measured on the old input does not
    describe the new one. Where those settings identify the input, the ID is left
    out, so that renaming it does not discard the reference. For a sampler this
    component does not know, only the ID is sure to tell two inputs apart.
    """
    if CONF_PIN in config:
        # The pin as the hidden ADC validated it: ``GPIO34``, ``34`` and
        # ``{number: 34}`` are the same input.
        pin = config[_KEY_GENERATED_ADC][CONF_PIN]
        number = pin[CONF_NUMBER] if isinstance(pin, dict) else pin
        return f"pin:{number}"
    sampler_id = config[CONF_VOLTAGE]
    blocks = _declaring_blocks(sampler_id)
    settings = "".join(
        _canonical(block, frozenset({sampler_id.id})) for block in blocks
    )
    if blocks and (
        not _SAMPLER_INPUT_KEYS.isdisjoint(blocks[-1])
        or blocks[-1].get(CONF_PLATFORM) in _SINGLE_INPUT_SAMPLERS
    ):
        return f"voltage:{settings}"
    return f"voltage:{sampler_id.id}:{settings}"


#: Shortest ``duration:`` of a calibration window, apart from "no limit".
MIN_CALIBRATION_DURATION_MS = 1000

CALIBRATION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_RATIO_IN_CLEAN_AIR): positive_finite_float,
        cv.Optional(CONF_DELAY, default="60s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_DURATION, default="0s"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_SAMPLE_COUNT, default=50): cv.int_range(min=2, max=1000),
        cv.Optional(CONF_PERSIST, default=True): cv.boolean,
    }
)


def _resolve_sensor(config: ConfigType) -> ResolvedSensor:
    """Resolve the curve of the entry.

    The one place that lists the configuration keys the coefficients are taken
    from, used by the validator and by the code generation alike, so the two
    cannot drift apart.
    """
    return resolve_sensor(
        config[CONF_SENSOR_TYPE],
        config.get(CONF_GAS),
        a=config.get(CONF_COEFFICIENT_A),
        b=config.get(CONF_COEFFICIENT_B),
        method=config.get(CONF_REGRESSION_METHOD),
        ratio_in_clean_air=config.get(CONF_RATIO_IN_CLEAN_AIR),
        rl=config.get(CONF_RL),
        vcc=config.get(CONF_VCC),
        min_ppm=config.get(CONF_MIN_PPM),
        max_ppm=config.get(CONF_MAX_PPM),
        curve=config[CONF_CURVE],
    )


def _validate_coefficients(label: str, method: str, a: float, b: float) -> None:
    """Reject a coefficient pair the regression cannot evaluate (log10 of a <= 0, 1/b)."""
    if method == "exponential":
        usable = a > 0
        need = "'coefficient_a:' > 0"
    elif method == "inverse":
        usable = a > 0 and b != 0
        need = "'coefficient_a:' > 0 and a non-zero 'coefficient_b:'"
    else:
        usable = a != 0
        need = "a non-zero 'coefficient_a:'"
    if not usable:
        raise cv.Invalid(
            f"{label} with 'regression_method: {method}' needs {need}, got "
            f"coefficient_a={a:g}, coefficient_b={b:g} - set 'coefficient_a:' and "
            f"'coefficient_b:' for this method or drop 'regression_method:'"
        )


def _adc_input_max(attenuation: str) -> tuple[float, bool]:
    """Measuring range of the internal ADC at an attenuation, for this target.

    The second value says whether the range comes from a table row for the target.
    It does not for an ESP32 variant the attenuation table has no entry for, where
    the narrowest known range is only a safe guess and a declared
    ``adc_input_max:`` is authoritative.

    The attenuation only describes the range on ESP32: A0 of the ESP8266 is a
    fixed 0 - 1.0 V input and the other targets use the recommended maximum input
    voltage.
    """
    if CORE.is_esp32:
        variant = get_esp32_variant()
        return (
            esp32_attenuation_input_max(variant, attenuation),
            esp32_attenuation_range_is_known(variant),
        )
    if CORE.is_esp8266:
        return ESP8266_ADC_INPUT_MAX_V, True
    return ESP32_ADC_INPUT_MAX_V, True


def _check_adc_range(
    config: ConfigType, vcc: float, input_max: float, pin_max: float
) -> None:
    """Refuse a wiring that puts more on the ADC pin than it survives or measures.

    The sensor output can reach ``vcc`` and the divider maps that onto the ADC
    pin, so ``vcc`` divided by the multiplier is the largest voltage the pin ever
    sees.
    """
    expected_max = vcc / _voltage_multiplier(config)
    if expected_max > pin_max + ADC_LIMIT_MARGIN_V:
        raise cv.Invalid(
            f"the sensor output can reach {vcc:.2f} V and the configured "
            f"divider maps that to {expected_max:.2f} V on the ADC pin, above "
            f"'adc_pin_max' ({pin_max:.2f} V) - that can damage the pin. Use "
            f"'voltage_divider: {{r1: 10.0, r2: 20.0}}' (-> 1.5) or "
            f"'{{r1: 10.0, r2: 10.0}}' (-> 2.0), or set 'adc_pin_max' to your "
            f"sampler's input limit (its supply voltage plus 0.3 V)"
        )
    if expected_max > input_max + ADC_LIMIT_MARGIN_V:
        raise cv.Invalid(
            f"the sensor output can reach {vcc:.2f} V and the configured "
            f"wiring maps that to {expected_max:.2f} V at the ADC input, above the "
            f"{input_max:.2f} V measuring range of the sampler - raise 'r1'/'r2', "
            "or declare 'adc_input_max:' for a sampler with a wider range"
        )


def _effective_input_max(
    label: str, config: ConfigType, known_max: float, known: bool
) -> float:
    """Range the divider is checked against.

    A declared ``adc_input_max:`` is authoritative, the same rule the merged
    ``mics_5524`` component follows: it describes the sampler the wiring feeds,
    which the configuration cannot otherwise know. It does not change what an
    internal ADC measures at its attenuation, so a declaration above that range
    is reported - the conversion flattens at the top of the scale there - and
    still used, because only the owner of the wiring can weigh that trade-off.
    """
    declared = config.get(CONF_ADC_INPUT_MAX)
    if declared is None:
        return known_max
    if known and declared > known_max:
        _LOGGER.warning(
            "%s: 'adc_input_max: %.2f' is above the %.2f V the ADC measures at "
            "its attenuation - the divider is checked against the declared "
            "range, and conversions above %.2f V flatten",
            label,
            declared,
            known_max,
            known_max,
        )
    return float(declared)


def _check_calibration_duration(
    calibration: ConfigType, sample_interval: TimePeriod
) -> None:
    """Refuse a ``duration:`` too short to take the samples a run needs.

    A run needs two valid samples and takes the first one ``sample_interval`` after
    it started, so a shorter window fails every time and, without a stored R0, is
    retried for ever. The floor covers the pace of the main loop and of a slow
    sampler.
    """
    duration = calibration[CONF_DURATION].total_milliseconds
    minimum = max(MIN_CALIBRATION_DURATION_MS, 3 * sample_interval.total_milliseconds)
    if 0 < duration < minimum:
        raise cv.Invalid(
            f"'{CONF_DURATION}:' of {duration} ms is too short to take two samples "
            f"'{CONF_SAMPLE_INTERVAL}:' apart - use at least {minimum} ms, or leave "
            f"'{CONF_DURATION}:' out to take '{CONF_SAMPLE_COUNT}:' samples",
            path=[CONF_CALIBRATION, CONF_DURATION],
        )


def _validate_config(config: ConfigType) -> ConfigType:
    """Cross-check the coefficients and resolve the compensation mode.

    Also enforces the type/gas/coefficient combination at compile time and
    resolves ``correction_mode``: the temperature/humidity compensation is
    selected as soon as both ambient measurements are linked, ``none`` is the
    explicit opt-out and a *partial* link fails here.
    """
    if calibration := config.get(CONF_CALIBRATION):
        _check_calibration_duration(calibration, config[CONF_SAMPLE_INTERVAL])

    if CONF_VOLTAGE in config:
        for key in (CONF_ADC_ATTENUATION, CONF_ADC_SAMPLES):
            if key in config:
                raise cv.Invalid(
                    f"'{key}:' configures the internal ADC of a 'pin:' sensor and has "
                    "no effect with 'voltage:' - configure the sampler itself instead"
                )

    # The pin is validated with the ADC platform's own schema, and first: a bad
    # pin has to be reported as such, not as one of the checks below.
    if CONF_PIN in config:
        config[_KEY_GENERATED_ADC] = _build_internal_adc(config)

        # Every `sample()` of the owned ADC averages `adc_samples:` conversions, and
        # `sample_count` of those run back to back inside one pass of the main loop.
        adc_samples = config.get(CONF_ADC_SAMPLES, 1)
        conversions = config[CONF_SAMPLE_COUNT] * adc_samples
        if conversions > MAX_CONVERSIONS_PER_READING:
            raise cv.Invalid(
                f"'sample_count: {config[CONF_SAMPLE_COUNT]}' with 'adc_samples: "
                f"{adc_samples}' samples the analog output {conversions} times per "
                f"reading, and the conversions run back to back inside one pass of "
                f"the main loop - at most {MAX_CONVERSIONS_PER_READING} are allowed, "
                "lower 'sample_count:' or 'adc_samples:'"
            )

    type_key = config[CONF_SENSOR_TYPE]
    label = label_for(type_key)

    try:
        resolved = _resolve_sensor(config)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err

    _validate_coefficients(resolved.label, resolved.method, resolved.a, resolved.b)

    # The built-in curves are fitted against RS/R0: fed R0/RS they run backwards.
    if config[CONF_RATIO_MODE] == "r0_rs" and not (
        CONF_COEFFICIENT_A in config and CONF_COEFFICIENT_B in config
    ):
        raise cv.Invalid(
            f"'{CONF_RATIO_MODE}: r0_rs' needs a curve fitted against R0/RS - set "
            f"'{CONF_COEFFICIENT_A}:' and '{CONF_COEFFICIENT_B}:'"
        )

    # The MQ-131 range is 0.01 - 1 ppm, which one decimal cannot show.
    config.setdefault(CONF_ACCURACY_DECIMALS, 3 if type_key == "MQ131" else 1)

    calibration = config.get(CONF_CALIBRATION)
    if (
        calibration is not None
        and resolved.ratio_in_clean_air <= 0.0
        and CONF_RATIO_IN_CLEAN_AIR not in calibration
    ):
        raise cv.Invalid(
            f"{resolved.label} has no published RS/R0 in clean air - set '{CONF_RATIO_IN_CLEAN_AIR}:'"
        )

    # The device clamps `a` / `b` to what it can evaluate (see `MQ_MAX_A`), so a
    # user supplied value outside that range must not be applied silently.
    for key, given, evaluated in (
        (CONF_COEFFICIENT_A, config.get(CONF_COEFFICIENT_A), resolved.a),
        (CONF_COEFFICIENT_B, config.get(CONF_COEFFICIENT_B), resolved.b),
    ):
        if given is not None and given != evaluated:
            _LOGGER.warning(
                "%s: '%s: %g' is outside the range the firmware evaluates and is "
                "clamped to %g - the curve it uses differs from the one you wrote",
                label,
                key,
                given,
                evaluated,
            )

    # The correction factor moves the measured ratio, so the value clean air is
    # expected to read is the ratio plus the factor. `r0_from_clean_air()` sets
    # R0 = RS_air / ratio_in_clean_air in either mode, so `r0_rs` evaluates the
    # inverse of the ratio above. Without a published ratio only a calibration
    # could need one, and that is rejected above, so there is nothing to check.
    ratio_in_clean_air = resolved.ratio_in_clean_air
    if calibration is not None and CONF_RATIO_IN_CLEAN_AIR in calibration:
        ratio_in_clean_air = calibration[CONF_RATIO_IN_CLEAN_AIR]
    clean_air_ratio = ratio_in_clean_air
    if config.get(CONF_CLEAN_AIR_DELTA) == "auto" and clean_air_ratio <= 0.0:
        raise cv.Invalid(
            f"'{CONF_CLEAN_AIR_DELTA}: auto' needs the RS/R0 ratio in clean air, "
            f"set '{CONF_RATIO_IN_CLEAN_AIR}:' or give the delta in ppm"
        )
    if clean_air_ratio > 0.0 and config[CONF_RATIO_MODE] == "r0_rs":
        clean_air_ratio = 1.0 / clean_air_ratio
    correction_factor = float(config[CONF_CORRECTION_FACTOR])
    corrected_ratio = clean_air_ratio + correction_factor
    if clean_air_ratio > 0.0 >= corrected_ratio:
        raise cv.Invalid(
            f"'correction_factor: {correction_factor:g}' moves the clean air ratio of "
            f"{label} ({clean_air_ratio:g} against 'ratio_mode: {config[CONF_RATIO_MODE]}') "
            f"to {corrected_ratio:g} - clean air would no longer be "
            "inside the range the curve describes"
        )

    if resolved.max_ppm <= resolved.min_ppm:
        raise cv.Invalid(
            f"max_ppm ({resolved.max_ppm}) must be greater than "
            f"min_ppm ({resolved.min_ppm})"
        )

    # `temperature:`/`humidity:` select the compensation together; linking only
    # one of them is always a mistake.
    source_keys = (CONF_TEMPERATURE, CONF_HUMIDITY)
    linked = [config.get(key) is not None for key in source_keys]
    missing_sources = [
        key for key, ok in zip(source_keys, linked, strict=True) if not ok
    ]
    if missing_sources and len(missing_sources) < len(source_keys):
        raise cv.Invalid(
            f"'temperature:' and 'humidity:' must be linked together, "
            f"missing: {', '.join(missing_sources)}"
        )
    if CONF_SOURCE_TIMEOUT in config and missing_sources:
        raise cv.Invalid(
            f"'{CONF_SOURCE_TIMEOUT}:' has no effect without 'temperature:' and "
            "'humidity:'"
        )

    correction_mode = config.get(CONF_CORRECTION_MODE)
    # `None` = the key was not written, i.e. the mode is derived from the links.
    explicit_mode = correction_mode
    if correction_mode is None:
        if missing_sources:
            correction_mode = "none"
            config[CONF_CORRECTION_MODE] = correction_mode
        elif resolved.tc is None:
            # The linked measurements cannot be used for this type: stay valid
            # and say so instead of failing a previously working configuration.
            correction_mode = "none"
            config[CONF_CORRECTION_MODE] = correction_mode
            _LOGGER.warning(
                "%s has no temperature/humidity correction model - the linked "
                "'temperature:'/'humidity:' are ignored",
                label,
            )
        else:
            correction_mode = "mqdatascience"
            config[CONF_CORRECTION_MODE] = correction_mode
            _LOGGER.info(
                "%s: 'temperature:'/'humidity:' are linked - enabling the '%s' "
                "compensation (write 'correction_mode: none' to opt out)",
                label,
                correction_mode,
            )

    if correction_mode != "none":
        if missing_sources:
            raise cv.Invalid(
                f"'correction_mode: {correction_mode}' needs ambient measurements, "
                f"missing: {', '.join(missing_sources)}"
            )
        if resolved.tc is None:
            raise cv.Invalid(
                f"{label} has no temperature/humidity correction model, "
                f"supported types: {', '.join(corrected_types())}"
            )
    elif not missing_sources and explicit_mode is not None:
        _LOGGER.info(
            "%s: temperature/humidity compensation disabled on request",
            label,
        )

    # R0 is stored normalized for the ambient conditions, so away from them clean
    # air measures the ratio times the correction (divided by it for `r0_rs`),
    # and the correction factor is added to that.
    if correction_mode != "none" and clean_air_ratio > 0.0:
        inverted = config[CONF_RATIO_MODE] == "r0_rs"
        lowest, highest = correction_range(resolved.tc)
        smallest = clean_air_ratio / highest if inverted else clean_air_ratio * lowest
        if smallest + correction_factor <= 0.0:
            raise cv.Invalid(
                f"'correction_factor: {correction_factor:g}' can move the clean air "
                f"ratio of {label} to {smallest + correction_factor:.3g} under ambient "
                f"compensation (it measures down to {smallest:.3g}) - clean air would "
                "then read as the top of the range"
            )

    if resolved.curve != CURVE_STANDARD:
        _LOGGER.info(
            "%s %s: coefficient dataset '%s' selected (a=%s, b=%s, method=%s)",
            label,
            resolved.gas,
            resolved.curve,
            resolved.a,
            resolved.b,
            resolved.method,
        )

    if CONF_R0 not in config and CONF_CALIBRATION not in config:
        _LOGGER.warning(
            "%s: neither 'r0:' nor 'calibration:' is set - the PPM output stays "
            "unknown until R0 is known (calibrate the sensor in clean air first)",
            label,
        )

    if resolved.heater_note:
        _LOGGER.info("%s: %s", label, resolved.heater_note)

    if requires_coefficients(type_key):
        _LOGGER.warning(
            "%s has no built-in coefficients in the reference library - make sure the "
            "'coefficient_a:'/'coefficient_b:' values you supplied match your sensor "
            "and target gas",
            label,
        )

    # ADC range guard: the sensor output can reach VCC and the divider maps that
    # onto the ADC pin.  Only meaningful when this component owns the pin, or when
    # the limits were declared for an external sampler (e.g. an ADS1115); the
    # sampler `voltage:` reads from is checked in `_final_validate_voltage_source()`
    # below, where its configuration can be looked up.
    if CONF_PIN in config or CONF_ADC_INPUT_MAX in config or CONF_ADC_PIN_MAX in config:
        if CONF_PIN in config:
            # The configured attenuation sets the measuring range of the internal ADC.
            input_max, known = _adc_input_max(
                config.get(CONF_ADC_ATTENUATION, _default_adc_attenuation())
            )
        else:
            # Without `pin:` the sampler is only known at final validation; here the
            # declared value is all there is to check the divider against.
            input_max, known = ESP32_ADC_INPUT_MAX_V, False
        _check_adc_range(
            config,
            resolved.vcc,
            _effective_input_max(label, config, input_max, known),
            float(config.get(CONF_ADC_PIN_MAX, ESP32_ADC_PIN_MAX_V)),
        )

    return config


def _ads1115_conversion_ms(sampler: ConfigType) -> float:
    """Blocking time of one ``sample()`` on an ADS1115, from its configuration."""
    from esphome.components.ads1115 import CONF_ADS1115_ID, CONF_CONTINUOUS_MODE

    if fv.get_declaring_config(sampler[CONF_ADS1115_ID]).get(
        CONF_CONTINUOUS_MODE, False
    ):
        # A conversion is always running; the sensor reads the last result.
        return 0.0
    # The validated config keeps the YAML keys ('8', '16_BITS').
    resolution = str(sampler.get(CONF_RESOLUTION, "16_BITS"))
    rate = str(sampler.get(CONF_SAMPLE_RATE, "860"))
    return _ADS1115_CONVERSION_MS[resolution][rate]


def _check_burst_time(
    config: ConfigType, platform: str | None, sampler: ConfigType
) -> None:
    """Keep one reading's back-to-back conversions from blocking the main loop.

    Only a platform that exposes its conversion time can be checked; an unknown one
    is reported, because ``sample_count:`` conversions still run in one loop pass.
    """
    sample_count = config[CONF_SAMPLE_COUNT]
    if platform != ADS1115_DOMAIN:
        if sample_count > 1:
            _LOGGER.warning(
                "%s: the conversion time of the sampler 'voltage:' reads from is not "
                "known to this component; 'sample_count: %s' conversions run back to "
                "back inside one pass of the main loop",
                label_for(config[CONF_SENSOR_TYPE]),
                sample_count,
            )
        return

    conversion_ms = _ads1115_conversion_ms(sampler)
    burst_ms = sample_count * conversion_ms
    if burst_ms > MAX_BURST_TIME_MS:
        raise cv.Invalid(
            f"'sample_count: {sample_count}' waits {burst_ms:.0f} ms on the ADS1115 "
            f"'voltage:' reads from (one conversion takes {conversion_ms:.0f} ms), and "
            f"those conversions run back to back inside one pass of the main loop - at "
            f"most {MAX_BURST_TIME_MS} ms are allowed, lower 'sample_count:' or raise "
            "the sampler's 'sample_rate:'"
        )


def _final_validate_voltage_source(config: ConfigType) -> None:
    """Check the sampler `voltage:` reads from and the wiring that feeds it.

    ``voltage:`` names another component's sensor, so what it reads from is only
    known once the whole configuration is validated - that is what final validation
    is for.  An internal ``adc`` sensor carries the attenuation its measuring range
    follows, so the same range and burst checks as for an owned ``pin:`` run against
    it, and one set to output raw counts is refused outright; any other sampler has a
    range of its own that has to be declared with ``adc_input_max:``.
    """
    if CONF_VOLTAGE not in config:
        return

    from esphome.components.adc import sensor as adc_sensor

    sampler = fv.get_declaring_config(config[CONF_VOLTAGE])
    if sampler.get(CONF_PLATFORM) == "ads1118":
        from esphome.components.ads1118 import sensor as ads1118_sensor

        if not ads1118_sensor.measures_voltage(config[CONF_VOLTAGE]):
            raise cv.Invalid(
                f"'voltage: {config[CONF_VOLTAGE]}' is the temperature sensor of an "
                "ADS1118, which does not read a voltage"
            )
    if sampler.get(CONF_PLATFORM) != ADC_DOMAIN:
        # A declared range is what `_validate_config` checked the divider against;
        # without one, nothing here says what an external sampler measures.
        if CONF_ADC_INPUT_MAX not in config:
            _LOGGER.warning(
                "%s: 'voltage:' reads from another sampler, whose input range cannot "
                "be deduced from the configuration - declare 'adc_input_max:' (and "
                "'adc_pin_max:' when it takes more) so the wiring is checked against it",
                label_for(config[CONF_SENSOR_TYPE]),
            )
        _check_burst_time(config, sampler.get(CONF_PLATFORM), sampler)
        return

    if sampler.get(CONF_RAW):
        # The `sample()` of such a sensor returns ADC counts, not volts, so every
        # reading would be a number of counts taken for a voltage.
        raise cv.Invalid(
            "'voltage:' reads from an internal ADC sensor that outputs raw counts "
            "('raw: true') - remove 'raw:' from it, it cannot be used as a voltage "
            "source"
        )

    # The sampler runs its own `samples:` conversions inside every `sample()`, and
    # `sample_count` of those run back to back in one pass of the main loop.
    samples = sampler.get(adc_sensor.CONF_SAMPLES, 1)
    conversions = config[CONF_SAMPLE_COUNT] * samples
    if conversions > MAX_CONVERSIONS_PER_READING:
        raise cv.Invalid(
            f"'sample_count: {config[CONF_SAMPLE_COUNT]}' with the 'samples: "
            f"{samples}' of the ADC sensor 'voltage:' reads from samples the analog "
            f"output {conversions} times per reading, and those conversions run back "
            f"to back inside one pass of the main loop - at most "
            f"{MAX_CONVERSIONS_PER_READING} are allowed, lower 'sample_count:' or "
            "the sampler's 'samples:'"
        )

    input_max, known = _adc_input_max(
        sampler.get(CONF_ATTENUATION, adc_sensor.DEFAULT_ATTENUATION)
    )
    _check_adc_range(
        config,
        float(config[CONF_VCC]),
        _effective_input_max(
            label_for(config[CONF_SENSOR_TYPE]), config, input_max, known
        ),
        float(config.get(CONF_ADC_PIN_MAX, ESP32_ADC_PIN_MAX_V)),
    )
    return


FINAL_VALIDATE_SCHEMA = _final_validate_voltage_source


def _validate_esp32_attenuation(value: str) -> str:
    """Reject an attenuation the ADC of this ESP32 variant does not have."""
    if (
        CORE.is_esp32
        and get_esp32_variant() == VARIANT_ESP32S31
        and value != _ESP32_S31_ATTENUATION
    ):
        raise cv.Invalid(
            f"'adc_attenuation: {value}' is not available on ESP32-S31, whose "
            "ADC has a single attenuation - remove 'adc_attenuation:' or set "
            f"'adc_attenuation: {_ESP32_S31_ATTENUATION}'"
        )
    return value


@schema_extractor("schema")
def _deferred_adc_pin(value: Any) -> Any:
    """Keep the ADC pin schema visible while validating the pin later.

    The pin is validated for real in ``_build_internal_adc()``, together with the
    rest of the generated ``adc`` entry. Returning the ADC's own validator during
    schema extraction keeps the GPIO metadata in the generated language schema.
    """
    from esphome.components.adc import validate_adc_pin

    if value == SCHEMA_EXTRACT:
        return validate_adc_pin
    return value


#: ``auto``, or a number of ppm that is not negative. Built from validators that
#: ``script/build_language_schema.py`` can look into.
_clean_air_delta = cv.Any(
    cv.one_of("auto", lower=True), cv.All(finite_float, cv.Range(min=0))
)


CONFIG_SCHEMA = cv.All(
    sensor.sensor_schema(
        MQGasSensor,
        unit_of_measurement=UNIT_PARTS_PER_MILLION,
        state_class=STATE_CLASS_MEASUREMENT,
        icon="mdi:molecule",
    )
    .extend(
        {
            cv.Required(CONF_SENSOR_TYPE): cv.All(cv.string, validate_sensor_type),
            cv.Optional(CONF_GAS): cv.All(cv.string, validate_gas),
            cv.Optional(CONF_VOLTAGE): cv.use_id(voltage_sampler.VoltageSampler),
            cv.Optional(CONF_PIN): _deferred_adc_pin,
            cv.Optional(CONF_ADC_ATTENUATION): cv.All(
                cv.only_on_esp32,
                cv.one_of(*ATTENUATION_MODES, lower=True),
                _validate_esp32_attenuation,
            ),
            cv.Optional(CONF_ADC_SAMPLES): cv.int_range(min=1, max=255),
            cv.Optional(CONF_VOLTAGE_MULTIPLIER): positive_finite_float,
            cv.Optional(CONF_VOLTAGE_DIVIDER): DIVIDER_SCHEMA,
            cv.Optional(CONF_ADC_INPUT_MAX): positive_finite_float,
            cv.Optional(CONF_ADC_PIN_MAX): positive_finite_float,
            cv.Optional(CONF_VCC, default=5.0): positive_finite_float,
            cv.Optional(CONF_RL, default=10.0): positive_finite_float,
            cv.Optional(CONF_R0): positive_finite_float,
            cv.Optional(CONF_COEFFICIENT_A): finite_float,
            cv.Optional(CONF_COEFFICIENT_B): finite_float,
            cv.Optional(CONF_REGRESSION_METHOD): cv.one_of(
                *REGRESSION_METHODS, lower=True
            ),
            cv.Optional(CONF_RATIO_MODE, default="rs_r0"): cv.one_of(
                *RATIO_MODES, lower=True
            ),
            cv.Optional(CONF_RATIO_IN_CLEAN_AIR): positive_finite_float,
            cv.Optional(CONF_SAMPLE_COUNT, default=2): cv.int_range(
                min=1, max=MAX_SAMPLE_COUNT
            ),
            cv.Optional(CONF_SAMPLE_INTERVAL, default="20ms"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(min=cv.TimePeriod(milliseconds=MIN_SAMPLE_INTERVAL_MS)),
            ),
            cv.Optional(
                CONF_WARMUP_TIME, default="0s"
            ): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_MIN_PPM): finite_float,
            cv.Optional(CONF_MAX_PPM): positive_finite_float,
            cv.Optional(CONF_CORRECTION_FACTOR, default=0.0): finite_float,
            cv.Optional(CONF_CLEAN_AIR_DELTA): cv.templatable(_clean_air_delta),
            cv.Optional(CONF_CORRECTION_MODE): cv.one_of(*CORRECTION_MODES, lower=True),
            cv.Optional(CONF_CORRECTION_CLAMP, default="absolute"): cv.one_of(
                *CORRECTION_CLAMPS, lower=True
            ),
            cv.Optional(CONF_CURVE, default=CURVE_STANDARD): cv.one_of(
                *CURVES, lower=True
            ),
            cv.Optional(CONF_TEMPERATURE): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_HUMIDITY): cv.use_id(sensor.Sensor),
            # Replaces the window learned from the publications of a source;
            # `never` is for one that only publishes when its value changes.
            cv.Optional(CONF_SOURCE_TIMEOUT): cv.All(
                cv.update_interval,
                cv.Range(
                    min=cv.TimePeriod(seconds=1),
                    max=cv.TimePeriod(milliseconds=SCHEDULER_DONT_RUN),
                ),
            ),
            cv.Optional(CONF_CALIBRATION): CALIBRATION_SCHEMA,
            # The mirrors of the measurement chain are owned by this component and
            # carry the diagnostic category, so Home Assistant keeps them out of
            # the way of the PPM entity.
            cv.Optional(CONF_RATIO_SENSOR): sensor.sensor_schema(
                accuracy_decimals=3,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_RS_SENSOR): sensor.sensor_schema(
                unit_of_measurement="kOhm",
                accuracy_decimals=3,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_VOLTAGE_SENSOR): sensor.sensor_schema(
                unit_of_measurement=UNIT_VOLT,
                accuracy_decimals=4,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CORRECTION_SENSOR): sensor.sensor_schema(
                accuracy_decimals=4,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_R0_SENSOR): sensor.sensor_schema(
                unit_of_measurement="kOhm",
                accuracy_decimals=4,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_LOG_SENSOR): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_LOG_PPM, default=False): cv.boolean,
        }
    )
    .extend(cv.polling_component_schema("60s")),
    cv.has_exactly_one_key(CONF_VOLTAGE, CONF_PIN),
    cv.has_at_most_one_key(CONF_VOLTAGE_DIVIDER, CONF_VOLTAGE_MULTIPLIER),
    # A boot calibration and a fixed R0 both define the reference. Either one may
    # be omitted: the R0 can also be restored from preferences or set by the
    # `mq_gas_sensors.calibrate_r0` action at run time.
    cv.has_at_most_one_key(CONF_R0, CONF_CALIBRATION),
    _validate_config,
)


async def _create_internal_adc(config: ConfigType) -> MockObj:
    """Instantiate the hidden, internal ``adc`` sensor used by ``pin:`` configurations.

    The entry was validated by :func:`_build_internal_adc`, here the ADC platform's
    own ``to_code`` is reused so attenuation, sampling count, calibration and
    platform specifics behave exactly like a hand written
    ``sensor: - platform: adc`` entry.
    """
    from esphome.components.adc import sensor as adc_sensor

    adc_config = config.get(_KEY_GENERATED_ADC)
    if adc_config is None:  # pragma: no cover - would be a bug in this component
        raise ValueError(
            f"internal adc sensor for '{config[CONF_ID].id}' was not generated, "
            "the 'pin:' configuration could not be validated"
        )

    await adc_sensor.to_code(adc_config)
    return await cg.get_variable(adc_config[CONF_ID])


async def _create_diagnostic(create: Any, key: str, setter: Any) -> None:
    """Create one diagnostic entity (a plain coroutine function, so it can be a job)."""
    await create(key, setter)


async def to_code(config: ConfigType) -> None:
    resolved = _resolve_sensor(config)

    calibration = config.get(CONF_CALIBRATION)
    ratio_in_clean_air = resolved.ratio_in_clean_air
    if calibration is not None and CONF_RATIO_IN_CLEAN_AIR in calibration:
        ratio_in_clean_air = calibration[CONF_RATIO_IN_CLEAN_AIR]

    if (source_id := config.get(CONF_VOLTAGE)) is not None:
        source = await cg.get_variable(source_id)
    else:
        source = await _create_internal_adc(config)
    # Created now, registered once the diagnostics exist: the filters of this sensor
    # may refer to them (`id(ratio).state`), and registering waits for every ID a
    # filter uses, so the diagnostics must be declared before that wait begins.
    var = cg.new_Pvariable(config[CONF_ID], source)
    await cg.register_component(var, config)

    cg.add(var.set_type(resolved.label))
    cg.add(var.set_gas(resolved.gas))
    cg.add(var.set_a(resolved.a))
    cg.add(var.set_b(resolved.b))
    cg.add(var.set_regression_method(REGRESSION_METHODS[resolved.method]))
    cg.add(var.set_ratio_mode(RATIO_MODES[config[CONF_RATIO_MODE]]))
    cg.add(var.set_rl(_effective_rl(config, resolved.rl)))
    cg.add(var.set_vcc(resolved.vcc))
    cg.add(var.set_ratio_in_clean_air(ratio_in_clean_air))
    cg.add(var.set_min_ppm(resolved.min_ppm))
    cg.add(var.set_max_ppm(resolved.max_ppm))
    multiplier = _voltage_multiplier(config)
    cg.add(var.set_voltage_multiplier(multiplier))
    # The calibration, its persistence and the `calibrate_r0` action are compiled
    # in only when a `calibration:` block asks for them (the action emits the same
    # define when it is used).
    if calibration is not None:
        cg.add_define(CALIBRATION_DEFINE)
        cg.add(
            var.set_preference_key(
                _preference_key(
                    resolved.vcc,
                    multiplier,
                    _effective_rl(config, resolved.rl),
                    ratio_in_clean_air,
                    sensor_type=f"{resolved.type_key}/{resolved.gas}",
                    sampler=_sampler_identity(config),
                    correction_mode=str(config[CONF_CORRECTION_MODE]),
                )
            )
        )
    cg.add(var.set_samples(config[CONF_SAMPLE_COUNT]))
    cg.add(var.set_sample_interval(config[CONF_SAMPLE_INTERVAL]))
    cg.add(var.set_warmup_time(config[CONF_WARMUP_TIME]))
    cg.add(var.set_correction_factor(config[CONF_CORRECTION_FACTOR]))
    cg.add(var.set_correction_mode(CORRECTION_MODES[config[CONF_CORRECTION_MODE]]))
    cg.add(var.set_correction_clamp(CORRECTION_CLAMPS[config[CONF_CORRECTION_CLAMP]]))

    if config[CONF_CORRECTION_MODE] != "none":
        # Only a build that can use the model compiles it in: without the define
        # `compute_correction_()` returns 1.0 and the ratio is used as it is read.
        cg.add_define("USE_MQ_GAS_SENSORS_CORRECTION")
        tc = resolved.tc
        if tc is None:  # pragma: no cover - already rejected by _validate_config
            raise ValueError(
                f"correction_mode is enabled but {resolved.label} has no "
                "temperature/humidity correction model"
            )
        cg.add(var.set_tc_coefficients(tc.a33, tc.b33, tc.c33, tc.a85, tc.b85, tc.c85))
        await cg.add_variable(var.set_temperature_source, config[CONF_TEMPERATURE])
        await cg.add_variable(var.set_humidity_source, config[CONF_HUMIDITY])
        cg.add_optional(var.set_source_timeout, config.get(CONF_SOURCE_TIMEOUT))

    cg.add_optional(var.set_r0, config.get(CONF_R0))

    if calibration is not None and CONF_R0 not in config:
        cg.add(
            var.set_calibration(
                True,
                ratio_in_clean_air,
                calibration[CONF_DELAY],
                calibration[CONF_DURATION],
                calibration[CONF_SAMPLE_COUNT],
                calibration[CONF_PERSIST],
            )
        )

    cg.add(var.set_log_ppm(config[CONF_LOG_PPM]))

    # The mirror is the only user of `text_sensor` here, so the member, its header
    # and the publish call are only compiled in when it is configured.
    if CONF_LOG_SENSOR in config:
        cg.add_define("USE_MQ_GAS_SENSORS_LOG_SENSOR")

    # The diagnostics are this component's own entities: they are created from its
    # configuration instead of being wired to sensors the user has to declare.
    sensors = sensor.sub_sensors(config)
    logs = text_sensor.sub_text_sensors(config)
    # Each one is its own job: a filter of one diagnostic may read another
    # (`id(r0).state`), and creating them one after the other would leave the first
    # waiting for an ID that is only declared once it returns.
    for key, setter in (
        (CONF_RATIO_SENSOR, var.set_ratio_sensor),
        (CONF_RS_SENSOR, var.set_rs_sensor),
        (CONF_VOLTAGE_SENSOR, var.set_voltage_sensor),
        (CONF_CORRECTION_SENSOR, var.set_correction_sensor),
        (CONF_R0_SENSOR, var.set_r0_sensor),
    ):
        CORE.add_job(_create_diagnostic, sensors, key, setter)
    CORE.add_job(_create_diagnostic, logs, CONF_LOG_SENSOR, var.set_log_sensor)
    # After the diagnostics are scheduled: a lambda may read one of them.
    if (delta := config.get(CONF_CLEAN_AIR_DELTA)) is not None:
        if isinstance(delta, Lambda):
            source = await cg.process_lambda(
                delta, [], capture="", return_type=cg.float_
            )
            cg.add(var.set_clean_air_delta_source(source))
        elif delta == "auto":
            cg.add(var.set_clean_air_delta_auto())
        else:
            cg.add(var.set_clean_air_delta(delta))
    await sensor.register_sensor(var, config)

    _LOGGER.debug(
        "%s %s: coefficient_a=%s coefficient_b=%s method=%s curve=%s "
        "ratio_in_clean_air=%s rl=%s vcc=%s range=%s..%s ppm correction=%s",
        resolved.label,
        resolved.gas,
        resolved.a,
        resolved.b,
        resolved.method,
        resolved.curve,
        ratio_in_clean_air,
        resolved.rl,
        resolved.vcc,
        resolved.min_ppm,
        resolved.max_ppm,
        config[CONF_CORRECTION_MODE],
    )


def _require_calibration_code(config: ConfigType) -> ConfigType:
    """Compile the calibration code in: the action calls into it."""
    cg.add_define(CALIBRATION_DEFINE)
    return config


CALIBRATE_R0_ACTION_SCHEMA = cv.All(
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(MQGasSensor),
        }
    ),
    _require_calibration_code,
)


automation.register_apply_action(
    "mq_gas_sensors.calibrate_r0",
    CALIBRATE_R0_ACTION_SCHEMA,
    automation.ApplyCall("start_calibration()"),
)
