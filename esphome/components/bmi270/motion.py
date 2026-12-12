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
from esphome.const import CONF_ID, CONF_OPEN_DRAIN
from esphome.core import EnumValue
from esphome.helpers import add_class_to_obj
from esphome.types import ConfigType

from . import BMI270Component, bmi270_ns

AUTO_LOAD = ["bmi270"]

DEPENDENCIES = ["i2c"]

CONF_AUX_ADDRESS = "aux_address"
CONF_AUX_DEVICE = "aux_device"
CONF_POWER_SAVE_ENABLED = "power_save_enabled"
CONF_FIFO_SELF_WAKEUP = "fifo_self_wakeup"
CONF_ACTIVE_LOW = "active_low"
CONF_PUSH_PULL = "push_pull"

# to_code skips the setters at these values, so each must match its member default in bmi270.h
DEFAULT_ACCELEROMETER_RANGE = "4G"
DEFAULT_ACCELEROMETER_ODR = "100HZ"
DEFAULT_GYROSCOPE_RANGE = "2000DPS"
DEFAULT_GYROSCOPE_ODR = "200HZ"
# The BMM150's fixed address
DEFAULT_AUX_ADDRESS = 0x10
DEFAULT_POWER_SAVE_ENABLED = False
DEFAULT_FIFO_SELF_WAKEUP = True
# Advanced features defaults
DEFAULT_ANY_MOTION_DURATION = "100ms"
DEFAULT_ANY_MOTION_THRESHOLD = 83
DEFAULT_NO_MOTION_DURATION = "100ms"
DEFAULT_NO_MOTION_THRESHOLD = 70
DEFAULT_SIGNIFICANT_MOTION_DURATION = "5000ms"
DEFAULT_INTERRUPTS = {}
DEFAULT_PIN1_LEVEL = CONF_ACTIVE_LOW
DEFAULT_PIN1_OUTPUT_MODE = CONF_PUSH_PULL
DEFAULT_PIN1_OUTPUT_ENABLED = False
DEFAULT_PIN1_INPUT_ENABLED = False
DEFAULT_PIN2_LEVEL = CONF_ACTIVE_LOW
DEFAULT_PIN2_OUTPUT_MODE = CONF_PUSH_PULL
DEFAULT_PIN2_OUTPUT_ENABLED = False
DEFAULT_PIN2_INPUT_ENABLED = False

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

# Motion binary sensors
CONF_ANY_MOTION_DURATION = "any_motion_duration"
CONF_ANY_MOTION_THRESHOLD = "any_motion_threshold"
CONF_NO_MOTION_DURATION = "no_motion_duration"
CONF_NO_MOTION_THRESHOLD = "no_motion_threshold"
CONF_SIGNIFICANT_MOTION_DURATION = "significant_motion_duration"

# Interrupts
CONF_INTERRUPTS = "interrupts"
CONF_PIN1 = "pin1"
CONF_PIN2 = "pin2"
BMI270Interrupts = bmi270_ns.enum("BMI270Interrupts")
INTERRUPTS = {
    "significant_motion": BMI270Interrupts.BMI270_INTERRUPT_SIGNIFICANT_MOTION,
    "step_counter": BMI270Interrupts.BMI270_INTERRUPT_STEP_COUNTER,
    "no_motion": BMI270Interrupts.BMI270_INTERRUPT_NO_MOTION,
    "any_motion": BMI270Interrupts.BMI270_INTERRUPT_ANY_MOTION,
}
INTERRUPTS_STANDARD = {
    "step_activity": BMI270Interrupts.BMI270_INTERRUPT_STEP_ACTIVITY,
    "wrist_wear": BMI270Interrupts.BMI270_INTERRUPT_WRIST_WEAR,
    "wrist_gesture": BMI270Interrupts.BMI270_INTERRUPT_WRIST_GESTURE,
}
INTERRUPTS_LEGACY = {
    "high_low_g": BMI270Interrupts.BMI270_INTERRUPT_HIGH_LOW_G,
    "tap": BMI270Interrupts.BMI270_INTERRUPT_TAP,
    "flat": BMI270Interrupts.BMI270_INTERRUPT_FLAT,
    "orientation": BMI270Interrupts.BMI270_INTERRUPT_ORIENTATION,
}

CONF_PIN1_LEVEL = "pin1_level"
CONF_PIN1_OUTPUT_MODE = "pin1_output_mode"
CONF_PIN1_OUTPUT_ENABLED = "pin1_output_enabled"
CONF_PIN1_INPUT_ENABLED = "pin1_input_enabled"
CONF_PIN2_LEVEL = "pin2_level"
CONF_PIN2_OUTPUT_MODE = "pin2_output_mode"
CONF_PIN2_OUTPUT_ENABLED = "pin2_output_enabled"
CONF_PIN2_INPUT_ENABLED = "pin2_input_enabled"
BMI270PinLevels = bmi270_ns.enum("BMI270PinLevels")
PIN_LEVELS = {
    CONF_ACTIVE_LOW: BMI270PinLevels.BMI270_PIN_LEVEL_ACTIVE_LOW,
    CONF_ACTIVE_HIGH: BMI270PinLevels.BMI270_PIN_LEVEL_ACTIVE_HIGH,
}
BMI270PinOutputModes = bmi270_ns.enum("BMI270PinModes")
PIN_OUTPUT_MODES = {
    CONF_PUSH_PULL: BMI270PinOutputModes.BMI270_PIN_OUTPUT_MODE_PUSH_PULL,
    CONF_OPEN_DRAIN: BMI270PinOutputModes.BMI270_PIN_OUTPUT_MODE_OPEN_DRAIN,
}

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
            cv.Optional(
                CONF_POWER_SAVE_ENABLED, default=DEFAULT_POWER_SAVE_ENABLED
            ): cv.boolean,
            cv.Optional(
                CONF_FIFO_SELF_WAKEUP, default=DEFAULT_FIFO_SELF_WAKEUP
            ): cv.boolean,
            # Advanced features config
            cv.Optional(
                CONF_ANY_MOTION_DURATION, default=DEFAULT_ANY_MOTION_DURATION
            ): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=0),
                    max=cv.TimePeriod(milliseconds=163820),
                ),
            ),
            cv.Optional(
                CONF_ANY_MOTION_THRESHOLD, default=DEFAULT_ANY_MOTION_THRESHOLD
            ): cv.int_range(0, 1000),
            cv.Optional(
                CONF_NO_MOTION_DURATION, default=DEFAULT_NO_MOTION_DURATION
            ): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=0),
                    max=cv.TimePeriod(milliseconds=163820),
                ),
            ),
            cv.Optional(
                CONF_NO_MOTION_THRESHOLD, default=DEFAULT_NO_MOTION_THRESHOLD
            ): cv.int_range(0, 1000),
            cv.Optional(
                CONF_SIGNIFICANT_MOTION_DURATION,
                default=DEFAULT_SIGNIFICANT_MOTION_DURATION,
            ): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=0),
                    max=cv.TimePeriod(milliseconds=163820),
                ),
            ),
            cv.Optional(CONF_INTERRUPTS, default=DEFAULT_INTERRUPTS): cv.Schema(
                {
                    cv.enum(
                        INTERRUPTS | INTERRUPTS_STANDARD | INTERRUPTS_LEGACY,
                        upper=False,
                    ): cv.ensure_list(cv.Any(CONF_PIN1, CONF_PIN2))
                }
            ),
            cv.Optional(CONF_PIN1_LEVEL, default=DEFAULT_PIN1_LEVEL): cv.enum(
                PIN_LEVELS, lower=True
            ),
            cv.Optional(
                CONF_PIN1_OUTPUT_MODE, default=DEFAULT_PIN1_OUTPUT_MODE
            ): cv.enum(PIN_OUTPUT_MODES, lower=True),
            cv.Optional(
                CONF_PIN1_OUTPUT_ENABLED, default=DEFAULT_PIN1_OUTPUT_ENABLED
            ): cv.boolean,
            cv.Optional(
                CONF_PIN1_INPUT_ENABLED, default=DEFAULT_PIN1_INPUT_ENABLED
            ): cv.boolean,
            cv.Optional(CONF_PIN2_LEVEL, default=DEFAULT_PIN2_LEVEL): cv.enum(
                PIN_LEVELS, lower=True
            ),
            cv.Optional(
                CONF_PIN2_OUTPUT_MODE, default=DEFAULT_PIN2_OUTPUT_MODE
            ): cv.enum(PIN_OUTPUT_MODES, lower=True),
            cv.Optional(
                CONF_PIN2_OUTPUT_ENABLED, default=DEFAULT_PIN2_OUTPUT_ENABLED
            ): cv.boolean,
            cv.Optional(
                CONF_PIN2_INPUT_ENABLED, default=DEFAULT_PIN2_INPUT_ENABLED
            ): cv.boolean,
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


def _final_validate(config: dict) -> None:
    if config[CONF_ANY_MOTION_DURATION].total_milliseconds % 20:
        raise cv.Invalid(
            f"{CONF_ANY_MOTION_DURATION} must be divisible by 20ms",
            path=[CONF_ANY_MOTION_DURATION],
        )
    if config[CONF_NO_MOTION_DURATION].total_milliseconds % 20:
        raise cv.Invalid(
            f"{CONF_NO_MOTION_DURATION} must be divisible by 20ms",
            path=[CONF_NO_MOTION_DURATION],
        )
    if config[CONF_SIGNIFICANT_MOTION_DURATION].total_milliseconds % 20:
        raise cv.Invalid(
            f"{CONF_SIGNIFICANT_MOTION_DURATION} must be divisible by 20ms",
            path=[CONF_SIGNIFICANT_MOTION_DURATION],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    interrupts = dict(INTERRUPTS)

    # The legacy config file is only needed by features this platform does not offer yet
    cg.add_define("USE_BMI270_STANDARD_CONFIG")
    var = cg.new_Pvariable(
        config[CONF_ID], cg.RawExpression("&bmi270::BMI270_STANDARD_VARIANT")
    )
    interrupts |= INTERRUPTS_STANDARD
    await register_motion_component(var, config)
    await i2c.register_i2c_device(var, config)

    # The C++ members already hold the schema defaults
    for key, default, setter in (
        (CONF_ACCELEROMETER_RANGE, DEFAULT_ACCELEROMETER_RANGE, var.set_accel_range),
        (CONF_ACCELEROMETER_ODR, DEFAULT_ACCELEROMETER_ODR, var.set_accel_odr),
        (CONF_GYROSCOPE_RANGE, DEFAULT_GYROSCOPE_RANGE, var.set_gyro_range),
        (CONF_GYROSCOPE_ODR, DEFAULT_GYROSCOPE_ODR, var.set_gyro_odr),
        (
            CONF_POWER_SAVE_ENABLED,
            DEFAULT_POWER_SAVE_ENABLED,
            var.set_power_save_enabled,
        ),
        (CONF_FIFO_SELF_WAKEUP, DEFAULT_FIFO_SELF_WAKEUP, var.set_fifo_self_wakeup),
        (
            CONF_ANY_MOTION_DURATION,
            DEFAULT_ANY_MOTION_DURATION,
            var.set_any_motion_duration,
        ),
        (
            CONF_ANY_MOTION_THRESHOLD,
            DEFAULT_ANY_MOTION_THRESHOLD,
            var.set_any_motion_threshold,
        ),
        (
            CONF_NO_MOTION_DURATION,
            DEFAULT_NO_MOTION_DURATION,
            var.set_no_motion_duration,
        ),
        (
            CONF_NO_MOTION_THRESHOLD,
            DEFAULT_NO_MOTION_THRESHOLD,
            var.set_no_motion_threshold,
        ),
        (
            CONF_SIGNIFICANT_MOTION_DURATION,
            DEFAULT_SIGNIFICANT_MOTION_DURATION,
            var.set_significant_motion_duration,
        ),
        (CONF_PIN1_LEVEL, DEFAULT_PIN1_LEVEL, var.set_pin1_level),
        (CONF_PIN1_OUTPUT_MODE, DEFAULT_PIN1_OUTPUT_MODE, var.set_pin1_output_mode),
        (
            CONF_PIN1_OUTPUT_ENABLED,
            DEFAULT_PIN1_OUTPUT_ENABLED,
            var.set_pin1_output_enabled,
        ),
        (
            CONF_PIN1_INPUT_ENABLED,
            DEFAULT_PIN1_INPUT_ENABLED,
            var.set_pin1_input_enabled,
        ),
        (CONF_PIN2_LEVEL, DEFAULT_PIN2_LEVEL, var.set_pin2_level),
        (CONF_PIN2_OUTPUT_MODE, DEFAULT_PIN2_OUTPUT_MODE, var.set_pin2_output_mode),
        (
            CONF_PIN2_OUTPUT_ENABLED,
            DEFAULT_PIN2_OUTPUT_ENABLED,
            var.set_pin2_output_enabled,
        ),
        (
            CONF_PIN2_INPUT_ENABLED,
            DEFAULT_PIN2_INPUT_ENABLED,
            var.set_pin2_input_enabled,
        ),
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

    interrupts_pin1: set[EnumValue] = set()
    for k in interrupts:
        # Change into EnumValue like cv.enum does
        k = add_class_to_obj(k, EnumValue)
        k.enum_value = interrupts[k]
        interrupts_pin1.add(k)
    interrupts_pin2: set[EnumValue] = set()
    for feat, pins in config[CONF_INTERRUPTS].items():
        interrupts_pin1.discard(feat)
        interrupts_pin2.discard(feat)
        for pin in pins:
            # Change into EnumValue like cv.enum does
            feat = add_class_to_obj(feat, EnumValue)
            feat.enum_value = interrupts[feat]
            if pin == CONF_PIN1:
                interrupts_pin1.add(feat)
            elif pin == CONF_PIN2:
                interrupts_pin2.add(feat)
            else:
                raise ValueError(f"Invalid pin name {pin!r}")

    cg.add(
        var.set_pins_interrupts(
            sorted(interrupts_pin1),
            sorted(interrupts_pin2),
        )
    )
