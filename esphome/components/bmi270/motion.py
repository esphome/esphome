from collections import Counter
from dataclasses import dataclass, field
import logging
import math

import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    CONF_ACCELEROMETER_ODR,
    CONF_ACCELEROMETER_RANGE,
    CONF_ACTIVE_HIGH,
    CONF_DOUBLE_TAP,
    CONF_GYROSCOPE_ODR,
    CONF_GYROSCOPE_RANGE,
    CONF_ON_DOUBLE_TAP,
    CONF_ON_TAP,
    CONF_TAP,
)
from esphome.components.motion import (
    AXES,
    CONF_AXES,
    CONF_ON_TRIPLE_TAP,
    motion_schema,
    register_motion_component,
    setup_tap,
    tap_schema,
    validate_axes,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BINARY_SENSOR,
    CONF_DURATION,
    CONF_ID,
    CONF_OPEN_DRAIN,
    CONF_THRESHOLD,
    CONF_TYPE,
)
from esphome.core import HexInt, core_data_accessor
from esphome.cpp_generator import UnaryOpExpression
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
CONF_INTERRUPTS = "interrupts"
CONF_PIN1 = "pin1"
CONF_PIN2 = "pin2"
CONF_OUTPUT_ENABLED = "output_enabled"
CONF_INPUT_ENABLED = "input_enabled"
CONF_MAX_GESTURE_DURATION = "max_gesture_duration"
CONF_QUIET_TIME_AFTER_GESTURE = "quiet_time_after_gesture"
CONF_WAIT_FOR_GESTURE_END = "wait_for_gesture_end"

# Binary sensor types, configured in binary_sensor.py
CONF_ANY_MOTION = "any_motion"
CONF_NO_MOTION = "no_motion"
CONF_SIGNIFICANT_MOTION = "significant_motion"
CONF_SINGLE_TAP = "single_tap"
CONF_TRIPLE_TAP = "triple_tap"

# Bits of INT_STATUS_0 and INTx_MAP_FEAT; only the legacy config file has tap detection
INTERRUPTS = {
    CONF_SIGNIFICANT_MOTION: 0x01,
    CONF_TAP: 0x08,
    CONF_NO_MOTION: 0x20,
    CONF_ANY_MOTION: 0x40,
}


# The TAP_1 enable bit of each tap and its tap block trigger; the ORIENT_ACT bit that
# reports the tap is the enable bit shifted up by TAP_ACTIVITY_SHIFT
@dataclass(frozen=True)
class Tap:
    enable: int
    trigger: str


TAPS = {
    CONF_SINGLE_TAP: Tap(enable=0x01, trigger=CONF_ON_TAP),
    CONF_DOUBLE_TAP: Tap(enable=0x02, trigger=CONF_ON_DOUBLE_TAP),
    CONF_TRIPLE_TAP: Tap(enable=0x04, trigger=CONF_ON_TRIPLE_TAP),
}
TAP_ACTIVITY_SHIFT = 5
# TAP_1 bits 7 to 4 are read-only and read 0x4; data_reg_en (bit 3) stays off for 200 Hz unfiltered data
TAP_1_BASE = 0x0040
# Where the legacy config file places TAP_1 to TAP_6: (page, register)
TAP_REGS = (
    (0x05, 0x30),
    (0x05, 0x34),
    (0x05, 0x36),
    (0x05, 0x3E),
    (0x06, 0x30),
    (0x06, 0x34),
)
# Bosch's BMI270 legacy application note: TAP_2 steps of 78.125 mg, recommended 0 to 15;
# TAP_3 and TAP_4 in 5 ms steps
TAP_THRESHOLD_STEP_G = 0.078125
TAP_THRESHOLD_RECOMMENDED_MAX_STEPS = 15
TAP_THRESHOLD_MAX_STEPS = 205  # 16g
TAP_DELAY_STEP_MS = 5


def _tap_delay_steps(value: cv.TimePeriod) -> cv.TimePeriod:
    if value.total_milliseconds % TAP_DELAY_STEP_MS:
        raise cv.Invalid(f"Must be a multiple of {TAP_DELAY_STEP_MS}ms")
    return value


TAP_DELAY = cv.All(cv.uint16_milliseconds(), _tap_delay_steps)


def _tap_threshold_steps(threshold_g: float) -> int:
    return math.floor(threshold_g / TAP_THRESHOLD_STEP_G + 0.5)


def _validate_tap(config: ConfigType) -> ConfigType:
    if _tap_threshold_steps(config[CONF_THRESHOLD]) > TAP_THRESHOLD_MAX_STEPS:
        raise cv.Invalid(
            f"Can be at most {TAP_THRESHOLD_MAX_STEPS * TAP_THRESHOLD_STEP_G:g}g",
            path=[CONF_THRESHOLD],
        )
    if (
        _tap_threshold_steps(config[CONF_THRESHOLD])
        > TAP_THRESHOLD_RECOMMENDED_MAX_STEPS
    ):
        _LOGGER.warning(
            "bmi270: %s is outside Bosch's recommended range of 0g to %sg",
            CONF_THRESHOLD,
            TAP_THRESHOLD_RECOMMENDED_MAX_STEPS * TAP_THRESHOLD_STEP_G,
        )
    for key, low, high in (
        (CONF_MAX_GESTURE_DURATION, 250, 1000),
        (CONF_QUIET_TIME_AFTER_GESTURE, 250, 500),
    ):
        if not low <= config[key].total_milliseconds <= high:
            _LOGGER.warning(
                "bmi270: %s is outside Bosch's recommended range of %sms to %sms",
                key,
                low,
                high,
            )
    return config


# Bosch's defaults, except the threshold: 0.7g is the 9 steps of the register's reset value
TAP_SCHEMA = cv.All(
    tap_schema(
        "0.7g",
        {
            # The chip watches one axis
            cv.Optional(CONF_AXES, default=["z"]): cv.All(
                validate_axes,
                cv.Length(max=1, msg="The BMI270 detects taps on one axis"),
            ),
            # TAP_3: the window for the whole tap sequence; TAP_4: the quiet time after it
            cv.Optional(CONF_MAX_GESTURE_DURATION, default="650ms"): TAP_DELAY,
            cv.Optional(CONF_QUIET_TIME_AFTER_GESTURE, default="400ms"): TAP_DELAY,
            cv.Optional(CONF_WAIT_FOR_GESTURE_END, default=False): cv.boolean,
        },
        require_trigger=False,
        triple_tap=True,
    ),
    _validate_tap,
)


def _tap_rows(tap: ConfigType, tap_enable: int) -> list[tuple[int, int, int]]:
    """The page, register and word of TAP_1 to TAP_6."""
    words = (
        TAP_1_BASE | tap_enable,
        _tap_threshold_steps(tap[CONF_THRESHOLD]),
        tap[CONF_MAX_GESTURE_DURATION].total_milliseconds // TAP_DELAY_STEP_MS,
        tap[CONF_QUIET_TIME_AFTER_GESTURE].total_milliseconds // TAP_DELAY_STEP_MS,
        int(tap[CONF_WAIT_FOR_GESTURE_END]),
        AXES.index(tap[CONF_AXES][0]),
    )
    return [
        (page, reg, word) for (page, reg), word in zip(TAP_REGS, words, strict=True)
    ]


# INTx_IO_CTRL bit of each pin option; all of them default to off
IO_CTRL_BITS = {
    CONF_ACTIVE_HIGH: 0x02,
    CONF_OPEN_DRAIN: 0x04,
    CONF_OUTPUT_ENABLED: 0x08,
    CONF_INPUT_ENABLED: 0x10,
}
PINS = (CONF_PIN1, CONF_PIN2)
PIN_SCHEMA = cv.Schema(
    {cv.Optional(key, default=False): cv.boolean for key in IO_CTRL_BITS}
)

PWR_CONF_ADV_POWER_SAVE = 0x01
PWR_CONF_FIFO_SELF_WAKEUP = 0x02


# The two words of each motion feature: word 1 holds the duration in 20 ms steps and these
# flags; word 2 holds the threshold, the enable bit and, at the shift, which bit of
# INT_STATUS_0 the output goes to. Significant motion has no threshold. standard and legacy
# are where each config file places the two words: (page, word 1 register, word 2 register).
@dataclass(frozen=True)
class MotionFeature:
    word1_flags: int
    enable: int
    output_shift: int
    standard: tuple[int, int, int]
    legacy: tuple[int, int, int]


MOTION_FEATURES = {
    CONF_ANY_MOTION: MotionFeature(
        0x0000, 0x8000, 11, (0x01, 0x3C, 0x3E), (0x01, 0x36, 0x38)
    ),
    CONF_NO_MOTION: MotionFeature(
        0x0000, 0x8000, 11, (0x02, 0x30, 0x32), (0x01, 0x3A, 0x3C)
    ),
    CONF_SIGNIFICANT_MOTION: MotionFeature(
        0x0000, 0x0001, 1, (0x02, 0x34, 0x3E), (0x03, 0x34, 0x3E)
    ),
}

AXIS_SELECT = {
    "x": 0x2000,
    "y": 0x4000,
    "z": 0x8000,
}


# Durations step in 20 ms over 13 bits, thresholds 0 to 1 g over 11 bits
MOTION_DURATION_STEP_MS = 20
MOTION_THRESHOLD_STEPS = 2047


def _feature_rows(sensor: ConfigType, legacy: bool) -> list[tuple[int, int, int]]:
    """The page, register and word of the two words that turn a motion binary sensor's feature on."""
    sensor_type = sensor[CONF_TYPE]
    feature = MOTION_FEATURES[sensor_type]
    page, word1_reg, word2_reg = feature.legacy if legacy else feature.standard
    axes = sum(AXIS_SELECT[axis] for axis in sensor.get(CONF_AXES, []))
    threshold = math.floor(sensor.get(CONF_THRESHOLD, 0) * MOTION_THRESHOLD_STEPS + 0.5)
    output = INTERRUPTS[sensor_type].bit_length()
    return [
        (
            page,
            word1_reg,
            sensor[CONF_DURATION].total_milliseconds // MOTION_DURATION_STEP_MS
            | axes
            | feature.word1_flags,
        ),
        (
            page,
            word2_reg,
            threshold | feature.enable | output << feature.output_shift,
        ),
    ]


@dataclass(frozen=True)
class BMI270Features:
    """What a hub's binary sensors and tap block turn on, worked out in final validation."""

    feature_rows: list[tuple[int, int, int]]
    int_map: list[int]
    # Any tap loads the legacy config file
    taps: bool


@dataclass
class BMI270Data:
    hubs: dict[str, BMI270Features] = field(default_factory=dict)


_get_data = core_data_accessor(DOMAIN, BMI270Data)


#  Enum proxies (must match the C++ enum values exactly)
BMI270AuxDevice = bmi270_ns.enum("BMI270AuxDevice")
BMI270Settings = bmi270_ns.struct("BMI270Settings")
BMI270FeatureRow = bmi270_ns.struct("BMI270FeatureRow")
# Each config file's variant and the define that compiles it in, by whether taps are on
VARIANTS = {
    False: (bmi270_ns.BMI270_STANDARD_VARIANT, "USE_BMI270_STANDARD_CONFIG"),
    True: (bmi270_ns.BMI270_LEGACY_VARIANT, "USE_BMI270_LEGACY_CONFIG"),
}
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
            cv.Optional(CONF_TAP): TAP_SCHEMA,
            cv.Optional(CONF_INTERRUPTS, default={}): cv.Schema(
                {
                    cv.Optional(name): cv.All(
                        cv.ensure_list(cv.one_of(*PINS)), cv.Length(min=1)
                    )
                    for name in INTERRUPTS
                }
            ),
            **{cv.Optional(pin, default={}): PIN_SCHEMA for pin in PINS},
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


def _final_validate(config: ConfigType) -> None:
    sensors = fv.platform_entries(
        domain=CONF_BINARY_SENSOR,
        platform=DOMAIN,
        match={CONF_BMI270_ID: config[CONF_ID]},
    )
    types = Counter(sensor[CONF_TYPE] for sensor in sensors)
    for sensor_type, count in types.items():
        if count > 1:
            raise cv.Invalid(
                f"Only one '{sensor_type}' binary sensor can use this bmi270",
                path=[CONF_ID],
            )
    # Any tap binary sensor or tap trigger loads the legacy config file
    tap = config.get(CONF_TAP, {})
    tap_enable = sum(
        t.enable for name, t in TAPS.items() if name in types or t.trigger in tap
    )
    if CONF_TAP in config and not tap_enable:
        raise cv.Invalid(
            "The tap block needs 'on_tap', 'on_double_tap' or 'on_triple_tap', "
            "or a tap binary sensor on this bmi270",
            path=[CONF_TAP],
        )
    for key, pins in config[CONF_INTERRUPTS].items():
        if key == CONF_TAP:
            if not tap_enable:
                raise cv.Invalid(
                    "The 'tap' interrupt needs a tap block trigger or a tap binary "
                    "sensor on this bmi270",
                    path=[CONF_INTERRUPTS, key],
                )
        elif key not in types:
            raise cv.Invalid(
                f"The '{key}' interrupt needs a '{key}' binary sensor on this bmi270",
                path=[CONF_INTERRUPTS, key],
            )
        for pin in pins:
            if not config[pin][CONF_OUTPUT_ENABLED]:
                raise cv.Invalid(
                    f"The '{key}' interrupt needs '{pin}: output_enabled: true' to "
                    "drive the pin; leave it out of 'interrupts' if only the binary "
                    "sensor needs it",
                    path=[CONF_INTERRUPTS, key],
                )
    used = {
        *(key for key in types if key in MOTION_FEATURES),
        *([CONF_TAP] if tap_enable else []),
    }
    interrupts = config[CONF_INTERRUPTS]
    # The chip only reports a feature in INT_STATUS_0 when it is mapped to a pin, so a
    # feature in use and not listed goes to a pin whose output is off
    quiet_pin = None
    if unlisted := sorted(used - interrupts.keys()):
        quiet_pin = next(
            (
                pin
                for pin in (CONF_PIN2, CONF_PIN1)
                if not config[pin][CONF_OUTPUT_ENABLED]
            ),
            None,
        )
        if quiet_pin is None:
            raise cv.Invalid(
                f"With both pin outputs on, list {', '.join(unlisted)} under "
                "'interrupts', so the chip can report them",
                path=[CONF_INTERRUPTS],
            )
    int_map = [
        sum(
            bit
            for key, bit in INTERRUPTS.items()
            if pin in interrupts.get(key, ()) or (pin == quiet_pin and key in unlisted)
        )
        for pin in PINS
    ]
    legacy = bool(tap_enable)
    rows = [
        row
        for sensor in sensors
        if sensor[CONF_TYPE] in MOTION_FEATURES
        for row in _feature_rows(sensor, legacy)
    ]
    if tap_enable:
        # Tap binary sensors without a tap block use its defaults
        rows += _tap_rows(config.get(CONF_TAP) or TAP_SCHEMA({}), tap_enable)
    # Sorted by page, so setup() writes FEAT_PAGE once per page
    _get_data().hubs[str(config[CONF_ID])] = BMI270Features(
        feature_rows=sorted(rows), int_map=int_map, taps=legacy
    )


FINAL_VALIDATE_SCHEMA = _final_validate


def _hex_array(values: list[int]) -> cg.ArrayInitializer:
    return cg.ArrayInitializer(*(HexInt(v) for v in values))


async def to_code(config: ConfigType) -> None:
    features = _get_data().hubs[str(config[CONF_ID])]
    variant, define = VARIANTS[features.taps]
    cg.add_define(define)
    tap = config.get(CONF_TAP)
    feature_rows = cg.nullptr
    if features.feature_rows:
        feature_rows = cg.shared_progmem_array(
            f"{config[CONF_ID].id}_feature_rows",
            BMI270FeatureRow,
            cg.ArrayInitializer(
                *(
                    cg.StructInitializer(
                        BMI270FeatureRow,
                        ("page", HexInt(page)),
                        ("reg", HexInt(reg)),
                        ("word", HexInt(word)),
                    )
                    for page, reg, word in features.feature_rows
                )
            ),
        )
    settings = cg.StructInitializer(
        BMI270Settings,
        ("variant", UnaryOpExpression("&", variant)),
        ("feature_rows", feature_rows),
        ("feature_row_count", len(features.feature_rows)),
        ("int_map", _hex_array(features.int_map)),
        (
            "io_ctrl",
            _hex_array(
                [
                    sum(bit for key, bit in IO_CTRL_BITS.items() if config[pin][key])
                    for pin in PINS
                ]
            ),
        ),
        (
            "pwr_conf",
            HexInt(
                (PWR_CONF_ADV_POWER_SAVE if config[CONF_POWER_SAVE_ENABLED] else 0)
                | (PWR_CONF_FIFO_SELF_WAKEUP if config[CONF_FIFO_SELF_WAKEUP] else 0)
            ),
        ),
        # The axis report_taps_() reports, only compiled with a tap block
        *([("tap_axis", AXES.index(tap[CONF_AXES][0]))] if tap is not None else []),
    )
    # A one-element PROGMEM array at file scope, whose name is the pointer the constructor takes
    settings_array = cg.shared_progmem_array(
        f"{config[CONF_ID].id}_settings",
        BMI270Settings,
        cg.ArrayInitializer(settings),
        share=False,
    )
    var = cg.new_Pvariable(config[CONF_ID], settings_array)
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

    if tap is not None:
        await setup_tap(var, tap)
