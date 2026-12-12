from dataclasses import dataclass, field
import logging

import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    CONF_ACCELEROMETER_ODR,
    CONF_ACCELEROMETER_RANGE,
    CONF_ACTIVE_HIGH,
    CONF_GYROSCOPE_ODR,
    CONF_GYROSCOPE_RANGE,
)
from esphome.components.motion import motion_schema, register_motion_component
import esphome.config_validation as cv
from esphome.const import CONF_BINARY_SENSOR, CONF_ID, CONF_OPEN_DRAIN, CONF_TYPE
from esphome.core import core_data_accessor
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_BMI270_ID, DOMAIN, BMI270Component, bmi270_ns

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["i2c"]

CONF_AUX_ADDRESS = "aux_address"
CONF_AUX_DEVICE = "aux_device"

# to_code skips the setters at these values, so each must match its member default in bmi270.h
DEFAULT_ACCELEROMETER_RANGE = "4G"
DEFAULT_ACCELEROMETER_ODR = "100HZ"
DEFAULT_GYROSCOPE_RANGE = "2000DPS"
DEFAULT_GYROSCOPE_ODR = "200HZ"
# The BMM150's fixed address
DEFAULT_AUX_ADDRESS = 0x10

CONF_POWER_SAVE_ENABLED = "power_save_enabled"
CONF_FIFO_SELF_WAKEUP = "fifo_self_wakeup"
CONF_ANY_MOTION_DURATION = "any_motion_duration"
CONF_ANY_MOTION_THRESHOLD = "any_motion_threshold"
CONF_NO_MOTION_DURATION = "no_motion_duration"
CONF_NO_MOTION_THRESHOLD = "no_motion_threshold"
CONF_SIGNIFICANT_MOTION_DURATION = "significant_motion_duration"
CONF_TAP_THRESHOLD = "tap_threshold"
CONF_MAX_DELAY_BETWEEN_TAPS = "max_delay_between_taps"
CONF_MIN_DELAY_BETWEEN_TAPS = "min_delay_between_taps"
CONF_MULTI_TAP_DEBOUNCE = "multi_tap_debounce"
CONF_TAP_AXIS = "tap_axis"
CONF_INTERRUPTS = "interrupts"
CONF_PIN1 = "pin1"
CONF_PIN2 = "pin2"
CONF_ACTIVE_LOW = "active_low"
CONF_PUSH_PULL = "push_pull"

# Binary sensor types, configured in binary_sensor.py
CONF_ANY_MOTION = "any_motion"
CONF_NO_MOTION = "no_motion"
CONF_SIGNIFICANT_MOTION = "significant_motion"
CONF_SINGLE_TAP = "single_tap"
CONF_DOUBLE_TAP = "double_tap"
CONF_TRIPLE_TAP = "triple_tap"
# TAP_1 enable bit of each tap sensor
TAP_SENSORS = {CONF_SINGLE_TAP: 0x01, CONF_DOUBLE_TAP: 0x02, CONF_TRIPLE_TAP: 0x04}
TAP_OPTIONS = (
    CONF_TAP_THRESHOLD,
    CONF_MAX_DELAY_BETWEEN_TAPS,
    CONF_MIN_DELAY_BETWEEN_TAPS,
    CONF_MULTI_TAP_DEBOUNCE,
    CONF_TAP_AXIS,
)
DEFAULT_TAP_THRESHOLD = 9
DEFAULT_MAX_DELAY_BETWEEN_TAPS_MS = 650
DEFAULT_MIN_DELAY_BETWEEN_TAPS_MS = 400
TAP_AXES = {"X": 0, "Y": 1, "Z": 2}
DEFAULT_TAP_AXIS = "Z"

# Bits of INT_STATUS_0 and INTx_MAP_FEAT, which differ between Bosch's two config files
INTERRUPTS_BOTH = {
    "significant_motion": 0x01,
    "step_counter": 0x02,
    "no_motion": 0x20,
    "any_motion": 0x40,
}
INTERRUPTS_LEGACY = {"high_low_g": 0x04, "tap": 0x08, "flat": 0x10, "orientation": 0x80}
INTERRUPTS_STANDARD = {"step_activity": 0x04, "wrist_wear": 0x08, "wrist_gesture": 0x10}

# INTx_IO_CTRL bits
PIN_LEVELS = {CONF_ACTIVE_LOW: 0x00, CONF_ACTIVE_HIGH: 0x02}
PIN_OUTPUT_MODES = {CONF_PUSH_PULL: 0x00, CONF_OPEN_DRAIN: 0x04}
IO_CTRL_OUTPUT_EN = 0x08
IO_CTRL_INPUT_EN = 0x10

PWR_CONF_ADV_POWER_SAVE = 0x01
PWR_CONF_FIFO_SELF_WAKEUP = 0x02
# The C++ default of pwr_conf_
DEFAULT_PWR_CONF = PWR_CONF_FIFO_SELF_WAKEUP

# Durations step in 20 ms over 13 bits, thresholds 0 to 1000 mg over 11 bits
MOTION_DURATION_STEP_MS = 20
MOTION_DURATION_MAX_MS = 8191 * MOTION_DURATION_STEP_MS
TAP_DELAY_STEP_MS = 5
ANYMO_1_ALL_AXES = 0xE000
ANYMO_2_EN = 0x8000
NOMO_1_ALL_AXES = 0xE000
NOMO_2_EN = 0x8000
SIGMO_2_EN = 0x0001


@dataclass
class BMI270Hub:
    legacy: bool
    binary_sensors: set[str]


@dataclass
class BMI270Data:
    hubs: dict[str, BMI270Hub] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, BMI270Data)

#  Enum proxies (must match the C++ enum values exactly)
BMI270AuxDevice = bmi270_ns.enum("BMI270AuxDevice")
BMI270AccelRange = bmi270_ns.enum("BMI270AccelRange")
ACCEL_RANGE_OPTIONS = BMI270AccelRange.options(
    "2G", "4G", "8G", "16G", prefix="BMI270_ACCEL_RANGE_"
)

BMI270GyroRange = bmi270_ns.enum("BMI270GyroRange")
GYRO_RANGE_OPTIONS = {
    "2000DPS": BMI270GyroRange.BMI270_GYRO_RANGE_2000,
    "1000DPS": BMI270GyroRange.BMI270_GYRO_RANGE_1000,
    "500DPS": BMI270GyroRange.BMI270_GYRO_RANGE_500,
    "250DPS": BMI270GyroRange.BMI270_GYRO_RANGE_250,
    "125DPS": BMI270GyroRange.BMI270_GYRO_RANGE_125,
}

BMI270AccelODR = bmi270_ns.enum("BMI270AccelODR")
ACCEL_ODR_OPTIONS = {
    "12_5HZ": BMI270AccelODR.BMI270_ACCEL_ODR_12_5,
    "25HZ": BMI270AccelODR.BMI270_ACCEL_ODR_25,
    "50HZ": BMI270AccelODR.BMI270_ACCEL_ODR_50,
    "100HZ": BMI270AccelODR.BMI270_ACCEL_ODR_100,
    "200HZ": BMI270AccelODR.BMI270_ACCEL_ODR_200,
    "400HZ": BMI270AccelODR.BMI270_ACCEL_ODR_400,
    "800HZ": BMI270AccelODR.BMI270_ACCEL_ODR_800,
    "1600HZ": BMI270AccelODR.BMI270_ACCEL_ODR_1600,
}

BMI270GyroODR = bmi270_ns.enum("BMI270GyroODR")
GYRO_ODR_OPTIONS = {
    "25HZ": BMI270GyroODR.BMI270_GYRO_ODR_25,
    "50HZ": BMI270GyroODR.BMI270_GYRO_ODR_50,
    "100HZ": BMI270GyroODR.BMI270_GYRO_ODR_100,
    "200HZ": BMI270GyroODR.BMI270_GYRO_ODR_200,
    "400HZ": BMI270GyroODR.BMI270_GYRO_ODR_400,
    "800HZ": BMI270GyroODR.BMI270_GYRO_ODR_800,
    "1600HZ": BMI270GyroODR.BMI270_GYRO_ODR_1600,
    "3200HZ": BMI270GyroODR.BMI270_GYRO_ODR_3200,
}


def _step_ms(step: int, maximum: str):
    def multiple_of_step(value: cv.TimePeriod) -> cv.TimePeriod:
        if value.total_milliseconds % step:
            raise cv.Invalid(f"Must be a multiple of {step}ms")
        return value

    return cv.All(
        cv.time_period_range(cv.positive_time_period_milliseconds, max=maximum),
        multiple_of_step,
    )


_motion_duration = _step_ms(MOTION_DURATION_STEP_MS, f"{MOTION_DURATION_MAX_MS}ms")
_tap_delay = _step_ms(TAP_DELAY_STEP_MS, "65535ms")


CONFIG_SCHEMA = (
    motion_schema(BMI270Component, has_accel=True, has_gyro=True)
    .extend(
        {
            cv.Optional(
                CONF_ACCELEROMETER_RANGE, default=DEFAULT_ACCELEROMETER_RANGE
            ): cv.enum(ACCEL_RANGE_OPTIONS, upper=True),
            cv.Optional(
                CONF_ACCELEROMETER_ODR, default=DEFAULT_ACCELEROMETER_ODR
            ): cv.enum(ACCEL_ODR_OPTIONS, upper=True),
            cv.Optional(CONF_GYROSCOPE_RANGE, default=DEFAULT_GYROSCOPE_RANGE): cv.enum(
                GYRO_RANGE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_ODR, default=DEFAULT_GYROSCOPE_ODR): cv.enum(
                GYRO_ODR_OPTIONS, upper=True
            ),
            cv.Optional(CONF_AUX_DEVICE, default="NONE"): cv.one_of(
                "NONE", "BMM150", upper=True
            ),
            cv.Optional(CONF_AUX_ADDRESS, default=DEFAULT_AUX_ADDRESS): cv.i2c_address,
            cv.Optional(CONF_POWER_SAVE_ENABLED, default=False): cv.boolean,
            cv.Optional(CONF_FIFO_SELF_WAKEUP, default=True): cv.boolean,
            cv.Optional(CONF_ANY_MOTION_DURATION, default="100ms"): _motion_duration,
            cv.Optional(CONF_ANY_MOTION_THRESHOLD, default=83): cv.int_range(0, 1000),
            cv.Optional(CONF_NO_MOTION_DURATION, default="100ms"): _motion_duration,
            cv.Optional(CONF_NO_MOTION_THRESHOLD, default=70): cv.int_range(0, 1000),
            cv.Optional(
                CONF_SIGNIFICANT_MOTION_DURATION, default="5000ms"
            ): _motion_duration,
            # Any tap option needs the legacy config file, so none has a default here
            cv.Optional(CONF_TAP_THRESHOLD): cv.int_range(0, 65535),
            cv.Optional(CONF_MAX_DELAY_BETWEEN_TAPS): _tap_delay,
            cv.Optional(CONF_MIN_DELAY_BETWEEN_TAPS): _tap_delay,
            cv.Optional(CONF_MULTI_TAP_DEBOUNCE): cv.boolean,
            cv.Optional(CONF_TAP_AXIS): cv.enum(TAP_AXES, upper=True),
            cv.Optional(CONF_INTERRUPTS, default={}): cv.Schema(
                {
                    cv.Optional(name): cv.ensure_list(cv.one_of(CONF_PIN1, CONF_PIN2))
                    for name in INTERRUPTS_BOTH
                    | INTERRUPTS_LEGACY
                    | INTERRUPTS_STANDARD
                }
            ),
            **{
                cv.Optional(f"{pin}_level", default=CONF_ACTIVE_LOW): cv.one_of(
                    *PIN_LEVELS, lower=True
                )
                for pin in (CONF_PIN1, CONF_PIN2)
            },
            **{
                cv.Optional(f"{pin}_output_mode", default=CONF_PUSH_PULL): cv.one_of(
                    *PIN_OUTPUT_MODES, lower=True
                )
                for pin in (CONF_PIN1, CONF_PIN2)
            },
            **{
                cv.Optional(f"{pin}_{option}", default=False): cv.boolean
                for pin in (CONF_PIN1, CONF_PIN2)
                for option in ("output_enabled", "input_enabled")
            },
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


def _warn_outside(config: ConfigType, key: str, low: int, high: int) -> None:
    if (value := config.get(key)) is None:
        return
    if isinstance(value, cv.TimePeriod):
        value = value.total_milliseconds
    if not low <= value <= high:
        _LOGGER.warning(
            "%s is outside Bosch's recommended range of %s to %s", key, low, high
        )


def _final_validate(config: ConfigType) -> None:
    """Choose Bosch's config file from the features this sensor uses."""
    binary_sensors = {
        entry[CONF_TYPE]
        for entry in fv.platform_entries(
            domain=CONF_BINARY_SENSOR,
            platform=DOMAIN,
            match={CONF_BMI270_ID: config[CONF_ID]},
        )
    }
    interrupts = config[CONF_INTERRUPTS]
    legacy = [
        *sorted(binary_sensors & TAP_SENSORS.keys()),
        *(key for key in TAP_OPTIONS if key in config),
        *(key for key in interrupts if key in INTERRUPTS_LEGACY),
    ]
    standard = [key for key in interrupts if key in INTERRUPTS_STANDARD]
    if legacy and standard:
        raise cv.Invalid(
            f"{', '.join(legacy)} need Bosch's legacy config file and "
            f"{', '.join(standard)} need the standard one; one sensor cannot use both"
        )
    _warn_outside(config, CONF_TAP_THRESHOLD, 0, 15)
    _warn_outside(config, CONF_MAX_DELAY_BETWEEN_TAPS, 250, 1000)
    _warn_outside(config, CONF_MIN_DELAY_BETWEEN_TAPS, 250, 500)
    _get_data().hubs[str(config[CONF_ID])] = BMI270Hub(
        legacy=bool(legacy), binary_sensors=binary_sensors
    )


FINAL_VALIDATE_SCHEMA = _final_validate


def _motion_threshold(milli_g: int) -> int:
    # 11 bits for 0 to 1000 mg, rounded to the nearest step
    return (milli_g * 2047 + 500) // 1000


def _motion_duration_steps(config: ConfigType, key: str) -> int:
    return config[key].total_milliseconds // MOTION_DURATION_STEP_MS


def _tap_delay_steps(config: ConfigType, key: str, default_ms: int) -> int:
    if (delay := config.get(key)) is not None:
        return delay.total_milliseconds // TAP_DELAY_STEP_MS
    return default_ms // TAP_DELAY_STEP_MS


async def to_code(config: ConfigType) -> None:
    hub = _get_data().hubs[str(config[CONF_ID])]
    variant = "LEGACY" if hub.legacy else "STANDARD"
    cg.add_define(f"USE_BMI270_{variant}_CONFIG")
    var = cg.new_Pvariable(
        config[CONF_ID], cg.RawExpression(f"&bmi270::BMI270_{variant}_VARIANT")
    )
    await register_motion_component(var, config)
    await i2c.register_i2c_device(var, config)

    # The C++ members already hold the schema defaults
    for key, default, setter in (
        (CONF_ACCELEROMETER_RANGE, DEFAULT_ACCELEROMETER_RANGE, var.set_accel_range),
        (CONF_ACCELEROMETER_ODR, DEFAULT_ACCELEROMETER_ODR, var.set_accel_odr),
        (CONF_GYROSCOPE_RANGE, DEFAULT_GYROSCOPE_RANGE, var.set_gyro_range),
        (CONF_GYROSCOPE_ODR, DEFAULT_GYROSCOPE_ODR, var.set_gyro_odr),
    ):
        if config[key] != default:
            cg.add(setter(config[key]))
    # The aux interface code only compiles when some instance has a BMM150; the
    # instance still records its own device, as another one may have none
    if config[CONF_AUX_DEVICE] == "BMM150":
        cg.add_define("USE_BMI270_BMM150")
        cg.add(var.set_aux_device(BMI270AuxDevice.BMI270_AUX_DEVICE_BMM150))
        if (address := config[CONF_AUX_ADDRESS]) != DEFAULT_AUX_ADDRESS:
            cg.add(var.set_aux_device_address(address))

    sensors = hub.binary_sensors
    if CONF_ANY_MOTION in sensors:
        cg.add(
            var.set_any_motion(
                _motion_duration_steps(config, CONF_ANY_MOTION_DURATION)
                | ANYMO_1_ALL_AXES,
                # The output goes to bit 6 of INT_STATUS_0
                _motion_threshold(config[CONF_ANY_MOTION_THRESHOLD])
                | (0x7 << 11)
                | ANYMO_2_EN,
            )
        )
    if CONF_NO_MOTION in sensors:
        cg.add(
            var.set_no_motion(
                _motion_duration_steps(config, CONF_NO_MOTION_DURATION)
                | NOMO_1_ALL_AXES,
                # The output goes to bit 5 of INT_STATUS_0
                _motion_threshold(config[CONF_NO_MOTION_THRESHOLD])
                | (0x6 << 11)
                | NOMO_2_EN,
            )
        )
    if CONF_SIGNIFICANT_MOTION in sensors:
        cg.add(
            var.set_significant_motion(
                _motion_duration_steps(config, CONF_SIGNIFICANT_MOTION_DURATION),
                # The output goes to bit 0 of INT_STATUS_0
                SIGMO_2_EN | (0x1 << 1),
            )
        )
    if tap_enable := sum(bit for key, bit in TAP_SENSORS.items() if key in sensors):
        cg.add(
            var.set_tap(
                tap_enable,
                config.get(CONF_TAP_THRESHOLD, DEFAULT_TAP_THRESHOLD),
                _tap_delay_steps(
                    config,
                    CONF_MAX_DELAY_BETWEEN_TAPS,
                    DEFAULT_MAX_DELAY_BETWEEN_TAPS_MS,
                ),
                _tap_delay_steps(
                    config,
                    CONF_MIN_DELAY_BETWEEN_TAPS,
                    DEFAULT_MIN_DELAY_BETWEEN_TAPS_MS,
                ),
                int(config.get(CONF_MULTI_TAP_DEBOUNCE, False)),
                TAP_AXES[config.get(CONF_TAP_AXIS, DEFAULT_TAP_AXIS)],
            )
        )

    # Interrupts not listed go to pin 1, so they all reach INT_STATUS_0
    available = INTERRUPTS_BOTH | (
        INTERRUPTS_LEGACY if hub.legacy else INTERRUPTS_STANDARD
    )
    interrupts = config[CONF_INTERRUPTS]
    pin1 = sum(bit for key, bit in available.items() if key not in interrupts)
    pin2 = 0
    for key, pins in interrupts.items():
        if CONF_PIN1 in pins:
            pin1 |= available[key]
        if CONF_PIN2 in pins:
            pin2 |= available[key]
    cg.add(var.set_interrupt_map(pin1, pin2))

    io_ctrl = [
        PIN_LEVELS[config[f"{pin}_level"]]
        | PIN_OUTPUT_MODES[config[f"{pin}_output_mode"]]
        | (IO_CTRL_OUTPUT_EN if config[f"{pin}_output_enabled"] else 0)
        | (IO_CTRL_INPUT_EN if config[f"{pin}_input_enabled"] else 0)
        for pin in (CONF_PIN1, CONF_PIN2)
    ]
    if any(io_ctrl):
        cg.add(var.set_int_io_ctrl(*io_ctrl))

    pwr_conf = (PWR_CONF_ADV_POWER_SAVE if config[CONF_POWER_SAVE_ENABLED] else 0) | (
        PWR_CONF_FIFO_SELF_WAKEUP if config[CONF_FIFO_SELF_WAKEUP] else 0
    )
    if pwr_conf != DEFAULT_PWR_CONF:
        cg.add(var.set_pwr_conf(pwr_conf))
