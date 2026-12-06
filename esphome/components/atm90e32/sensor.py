import logging
import math

import esphome.codegen as cg
from esphome.components import sensor, spi
import esphome.config_validation as cv
from esphome.const import (
    CONF_APPARENT_POWER,
    CONF_CURRENT,
    CONF_FORWARD_ACTIVE_ENERGY,
    CONF_FREQUENCY,
    CONF_ID,
    CONF_LINE_FREQUENCY,
    CONF_PHASE_A,
    CONF_PHASE_ANGLE,
    CONF_PHASE_B,
    CONF_PHASE_C,
    CONF_POWER,
    CONF_POWER_FACTOR,
    CONF_REACTIVE_POWER,
    CONF_REVERSE_ACTIVE_ENERGY,
    CONF_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_CURRENT_AC,
)
from esphome.types import ConfigType

from . import atm90e32_ns

_LOGGER = logging.getLogger(__name__)

CONF_CHIP_TEMPERATURE = "chip_temperature"
CONF_GAIN_PGA = "gain_pga"
CONF_CURRENT_PHASES = "current_phases"
CONF_GAIN_VOLTAGE = "gain_voltage"
CONF_GAIN_CT = "gain_ct"
CONF_OFFSET_VOLTAGE = "offset_voltage"
CONF_OFFSET_CURRENT = "offset_current"
CONF_OFFSET_ACTIVE_POWER = "offset_active_power"
CONF_OFFSET_REACTIVE_POWER = "offset_reactive_power"
CONF_HARMONIC_POWER = "harmonic_power"
CONF_PEAK_CURRENT = "peak_current"
CONF_PEAK_CURRENT_SIGNED = "peak_current_signed"
CONF_ENABLE_OFFSET_CALIBRATION = "enable_offset_calibration"
CONF_ENABLE_GAIN_CALIBRATION = "enable_gain_calibration"
CONF_PHASE_STATUS = "phase_status"
CONF_FREQUENCY_STATUS = "frequency_status"
CONF_THRESHOLDS = "thresholds"
CONF_ALLOW_UNSAFE_THRESHOLDS = "allow_unsafe_thresholds"
CONF_VOLTAGE_NOMINAL = "voltage_nominal"
CONF_VOLTAGE_SAG_PCT = "voltage_sag_pct"
CONF_VOLTAGE_PEAK_PCT = "voltage_peak_pct"
CONF_VOLTAGE_SAG_V = "voltage_sag_v"
CONF_VOLTAGE_PEAK_V = "voltage_peak_v"
CONF_CURRENT_PEAK = "current_peak"
CONF_FREQUENCY_LOW_HZ = "frequency_low_hz"
CONF_FREQUENCY_HIGH_HZ = "frequency_high_hz"
UNIT_DEG = "degrees"
PHASES = (CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)
LINE_FREQS = {
    "50HZ": 50,
    "60HZ": 60,
}
CURRENT_PHASES = {
    "2": 2,
    "3": 3,
}
PGA_GAINS = {
    "1X": 0x0,
    "2X": 0x15,
    "4X": 0x2A,
}

DEFAULT_VOLTAGE_SAG_PCT = 0.78
DEFAULT_VOLTAGE_PEAK_PCT = 1.22
# IRMS saturates at 65.535 A, so a higher limit could never be exceeded.
MAX_CURRENT_PEAK_A = 65.53
MAX_FREQUENCY_HZ = 655.35
DEFAULT_FREQUENCY_THRESHOLD_BAND_HZ = 3.0

ATM90E32Component = atm90e32_ns.class_(
    "ATM90E32Component", cg.PollingComponent, spi.SPIDevice
)

ATM90E32_PHASE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE, accuracy_decimals=2
        ),
        cv.Optional(CONF_CURRENT): sensor.sensor_schema(
            kind=sensor.CURRENT, accuracy_decimals=2
        ),
        cv.Optional(CONF_POWER): sensor.sensor_schema(
            kind=sensor.POWER, accuracy_decimals=2
        ),
        cv.Optional(CONF_REACTIVE_POWER): sensor.sensor_schema(
            kind=sensor.REACTIVE_POWER, accuracy_decimals=2
        ),
        cv.Optional(CONF_APPARENT_POWER): sensor.sensor_schema(
            kind=sensor.APPARENT_POWER, accuracy_decimals=2
        ),
        cv.Optional(CONF_POWER_FACTOR): sensor.sensor_schema(
            kind=sensor.POWER_FACTOR, accuracy_decimals=2
        ),
        cv.Optional(CONF_FORWARD_ACTIVE_ENERGY): sensor.sensor_schema(
            kind=sensor.ENERGY_WH, accuracy_decimals=2
        ),
        cv.Optional(CONF_REVERSE_ACTIVE_ENERGY): sensor.sensor_schema(
            kind=sensor.ENERGY_WH, accuracy_decimals=2
        ),
        cv.Optional(CONF_PHASE_ANGLE): sensor.sensor_schema(
            kind=sensor.ANGLE, accuracy_decimals=2
        ),
        cv.Optional(CONF_HARMONIC_POWER): sensor.sensor_schema(
            kind=sensor.POWER, accuracy_decimals=2
        ),
        cv.Optional(CONF_PEAK_CURRENT): sensor.sensor_schema(
            kind=sensor.CURRENT, accuracy_decimals=2
        ),
        cv.Optional(CONF_GAIN_VOLTAGE, default=7305): cv.uint16_t,
        cv.Optional(CONF_GAIN_CT, default=27961): cv.uint16_t,
        cv.Optional(CONF_OFFSET_VOLTAGE, default=0): cv.int_,
        cv.Optional(CONF_OFFSET_CURRENT, default=0): cv.int_,
        cv.Optional(CONF_OFFSET_ACTIVE_POWER, default=0): cv.int_,
        cv.Optional(CONF_OFFSET_REACTIVE_POWER, default=0): cv.int_,
    }
)


POSITIVE_VOLTAGE = cv.All(cv.voltage, cv.positive_not_null_float)
THRESHOLD_PERCENT = cv.All(
    cv.unbounded_percentage, cv.float_range(min=0, min_included=False, max=2.0)
)
REGISTER_FREQUENCY = cv.All(
    cv.frequency, cv.float_range(min=0, min_included=False, max=MAX_FREQUENCY_HZ)
)

THRESHOLDS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ALLOW_UNSAFE_THRESHOLDS, default=False): cv.boolean,
        cv.Optional(CONF_VOLTAGE_NOMINAL): POSITIVE_VOLTAGE,
        cv.Exclusive(CONF_VOLTAGE_SAG_PCT, "voltage_sag_threshold"): THRESHOLD_PERCENT,
        cv.Exclusive(CONF_VOLTAGE_SAG_V, "voltage_sag_threshold"): POSITIVE_VOLTAGE,
        cv.Exclusive(
            CONF_VOLTAGE_PEAK_PCT, "voltage_peak_threshold"
        ): THRESHOLD_PERCENT,
        cv.Exclusive(CONF_VOLTAGE_PEAK_V, "voltage_peak_threshold"): POSITIVE_VOLTAGE,
        cv.Optional(CONF_CURRENT_PEAK): cv.All(
            cv.current,
            cv.float_range(min=0, min_included=False, max=MAX_CURRENT_PEAK_A),
        ),
        cv.Optional(CONF_FREQUENCY_LOW_HZ): REGISTER_FREQUENCY,
        cv.Optional(CONF_FREQUENCY_HIGH_HZ): REGISTER_FREQUENCY,
    }
)


def _default_voltage_nominal(line_frequency: int) -> float:
    return 120.0 if line_frequency == 60 else 220.0


def _resolve_thresholds(config: ConfigType) -> ConfigType:
    line_frequency = config[CONF_LINE_FREQUENCY].enum_value
    resolved = dict(config[CONF_THRESHOLDS])
    nominal_voltage = resolved.setdefault(
        CONF_VOLTAGE_NOMINAL, _default_voltage_nominal(line_frequency)
    )
    for volts_key, pct_key, default_pct in (
        (CONF_VOLTAGE_SAG_V, CONF_VOLTAGE_SAG_PCT, DEFAULT_VOLTAGE_SAG_PCT),
        (CONF_VOLTAGE_PEAK_V, CONF_VOLTAGE_PEAK_PCT, DEFAULT_VOLTAGE_PEAK_PCT),
    ):
        resolved.setdefault(
            volts_key, nominal_voltage * resolved.get(pct_key, default_pct)
        )
    resolved.setdefault(
        CONF_FREQUENCY_LOW_HZ, line_frequency - DEFAULT_FREQUENCY_THRESHOLD_BAND_HZ
    )
    resolved.setdefault(
        CONF_FREQUENCY_HIGH_HZ, line_frequency + DEFAULT_FREQUENCY_THRESHOLD_BAND_HZ
    )
    return resolved


def _validate_thresholds(config: ConfigType) -> ConfigType:
    configured = config[CONF_THRESHOLDS]
    thresholds = _resolve_thresholds(config)
    nominal_voltage = thresholds[CONF_VOLTAGE_NOMINAL]
    sag_voltage = thresholds[CONF_VOLTAGE_SAG_V]
    peak_voltage = thresholds[CONF_VOLTAGE_PEAK_V]

    if not thresholds[CONF_ALLOW_UNSAFE_THRESHOLDS]:
        for key, ratio, low, high in (
            (CONF_VOLTAGE_SAG_V, sag_voltage / nominal_voltage, 0.50, 0.99),
            (CONF_VOLTAGE_PEAK_V, peak_voltage / nominal_voltage, 1.01, 1.50),
        ):
            if not low <= ratio <= high:
                raise cv.Invalid(
                    f"thresholds.{key} must be between {low:.0%} and {high:.0%} of voltage_nominal; "
                    "set thresholds.allow_unsafe_thresholds: true to override."
                )

    if not sag_voltage < nominal_voltage < peak_voltage:
        raise cv.Invalid(
            "Invalid voltage thresholds: expected sag < nominal < peak "
            f"(got {sag_voltage:.3f}V < {nominal_voltage:.3f}V < {peak_voltage:.3f}V)."
        )

    frequency_low = thresholds[CONF_FREQUENCY_LOW_HZ]
    frequency_high = thresholds[CONF_FREQUENCY_HIGH_HZ]

    if round(frequency_low * 100) >= round(frequency_high * 100):
        raise cv.Invalid(
            "thresholds.frequency_low_hz must be lower than thresholds.frequency_high_hz "
            "at the register resolution of 0.01Hz."
        )

    # Each limit counts as set by the user when any key it is derived from was given.
    for gain_key, scale, registers in (
        (
            CONF_GAIN_VOLTAGE,
            100,
            (
                (
                    CONF_VOLTAGE_SAG_V,
                    min,
                    (CONF_VOLTAGE_NOMINAL, CONF_VOLTAGE_SAG_PCT, CONF_VOLTAGE_SAG_V),
                ),
                (
                    CONF_VOLTAGE_PEAK_V,
                    max,
                    (CONF_VOLTAGE_NOMINAL, CONF_VOLTAGE_PEAK_PCT, CONF_VOLTAGE_PEAK_V),
                ),
            ),
        ),
        (CONF_GAIN_CT, 1000, ((CONF_CURRENT_PEAK, max, (CONF_CURRENT_PEAK,)),)),
    ):
        explicit = {
            key: any(source in configured for source in sources)
            for key, _, sources in registers
        }
        # A legacy config without current_peak keeps the fixed OITH register value.
        if gain_key == CONF_GAIN_CT and not explicit[CONF_CURRENT_PEAK]:
            continue
        gains = {config[phase][gain_key] for phase in PHASES if phase in config}
        if not gains or 0 in gains:
            if not any(explicit.values()):
                continue
            raise cv.Invalid(
                f"Thresholds require at least one phase and a nonzero {gain_key} on every configured phase."
            )
        for key, select_gain, _ in registers:
            gain = select_gain(gains)
            limit = 65535 * gain / (scale * math.sqrt(2) * 16384)
            if thresholds[key] <= limit:
                continue
            message = (
                f"thresholds.{key} ({thresholds[key]:.1f}) cannot fit the 16-bit threshold register with "
                f"{gain_key}: {gain}; the highest value that fits is {limit:.1f}"
            )
            if explicit[key]:
                raise cv.Invalid(
                    f"{message}. Increase {gain_key} or lower the threshold."
                )
            # Defaults are only warned about so existing configs keep building; the register is clamped.
            _LOGGER.warning(
                "%s. The default is clamped to the register maximum, so this alarm cannot trigger; "
                "set thresholds.%s to at most %.1f to use it.",
                message,
                key,
                limit,
            )

    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ATM90E32Component),
            cv.Optional(CONF_PHASE_A): ATM90E32_PHASE_SCHEMA,
            cv.Optional(CONF_PHASE_B): ATM90E32_PHASE_SCHEMA,
            cv.Optional(CONF_PHASE_C): ATM90E32_PHASE_SCHEMA,
            cv.Optional(CONF_FREQUENCY): sensor.sensor_schema(
                kind=sensor.FREQUENCY, icon=ICON_CURRENT_AC, accuracy_decimals=1
            ),
            cv.Optional(CONF_CHIP_TEMPERATURE): sensor.sensor_schema(
                kind=sensor.TEMPERATURE, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Required(CONF_LINE_FREQUENCY): cv.enum(LINE_FREQS, upper=True),
            cv.Optional(CONF_CURRENT_PHASES, default="3"): cv.enum(
                CURRENT_PHASES, upper=True
            ),
            cv.Optional(CONF_GAIN_PGA, default="1X"): cv.enum(PGA_GAINS, upper=True),
            cv.Optional(CONF_PEAK_CURRENT_SIGNED, default=False): cv.boolean,
            cv.Optional(CONF_ENABLE_OFFSET_CALIBRATION, default=False): cv.boolean,
            cv.Optional(CONF_ENABLE_GAIN_CALIBRATION, default=False): cv.boolean,
            cv.Optional(CONF_THRESHOLDS, default={}): THRESHOLDS_SCHEMA,
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(spi.spi_device_schema()),
    _validate_thresholds,
)


async def to_code(config: ConfigType) -> None:
    var = await spi.new_spi_component(config)
    cg.add(var.set_instance_id(str(config[CONF_ID])))

    for i, phase in enumerate(PHASES):
        if phase not in config:
            continue
        conf = config[phase]
        cg.add(var.set_volt_gain(i, conf[CONF_GAIN_VOLTAGE]))
        cg.add(var.set_ct_gain(i, conf[CONF_GAIN_CT]))
        cg.add(var.set_voltage_offset(i, conf[CONF_OFFSET_VOLTAGE]))
        cg.add(var.set_current_offset(i, conf[CONF_OFFSET_CURRENT]))
        cg.add(var.set_active_power_offset(i, conf[CONF_OFFSET_ACTIVE_POWER]))
        cg.add(var.set_reactive_power_offset(i, conf[CONF_OFFSET_REACTIVE_POWER]))
    sensors = sensor.sub_sensors(config, hub=var)
    await sensors.indexed(
        PHASES,
        CONF_VOLTAGE,
        CONF_CURRENT,
        CONF_POWER,
        CONF_REACTIVE_POWER,
        CONF_APPARENT_POWER,
        CONF_POWER_FACTOR,
        CONF_FORWARD_ACTIVE_ENERGY,
        CONF_REVERSE_ACTIVE_ENERGY,
        CONF_PHASE_ANGLE,
        CONF_HARMONIC_POWER,
        CONF_PEAK_CURRENT,
    )
    await sensors(CONF_FREQUENCY, var.set_freq_sensor)
    await sensors(CONF_CHIP_TEMPERATURE, var.set_chip_temperature_sensor)
    cg.add(var.set_line_freq(config[CONF_LINE_FREQUENCY]))
    cg.add(var.set_current_phases(config[CONF_CURRENT_PHASES]))
    cg.add(var.set_pga_gain(config[CONF_GAIN_PGA]))
    cg.add(var.set_peak_current_signed(config[CONF_PEAK_CURRENT_SIGNED]))
    cg.add(var.set_enable_offset_calibration(config[CONF_ENABLE_OFFSET_CALIBRATION]))
    cg.add(var.set_enable_gain_calibration(config[CONF_ENABLE_GAIN_CALIBRATION]))

    # The user's keys stay as written so `esphome config` output can be loaded again.
    thresholds = _resolve_thresholds(config)
    cg.add(var.set_threshold_voltage_sag_v(thresholds[CONF_VOLTAGE_SAG_V]))
    cg.add(var.set_threshold_voltage_peak_v(thresholds[CONF_VOLTAGE_PEAK_V]))
    cg.add_optional(var.set_threshold_current_peak_a, thresholds.get(CONF_CURRENT_PEAK))
    cg.add(
        var.set_frequency_thresholds(
            round(thresholds[CONF_FREQUENCY_LOW_HZ] * 100),
            round(thresholds[CONF_FREQUENCY_HIGH_HZ] * 100),
        )
    )
