from functools import partial

from esphome import preferences
import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_STILL_THRESHOLD,
    DEVICE_CLASS_DISTANCE,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_FREQUENCY,
    ENTITY_CATEGORY_CONFIG,
    ICON_PULSE,
    ICON_SIGNAL,
    ICON_TIMELAPSE,
    UNIT_DECIBEL,
    UNIT_HERTZ,
    UNIT_METER,
    UNIT_SECOND,
)
from esphome.types import ConfigType

from . import CONF_LD2410S_ID, LD2410SComponent, Parameter, Threshold

DEPENDENCIES = ["ld2410s"]

CONF_DISTANCE_REPORTING_FREQUENCY = "distance_reporting_frequency"
CONF_MAX_DISTANCE = "max_distance"
CONF_MIN_DISTANCE = "min_distance"
CONF_NO_DELAY = "no_delay"
CONF_ABSENCE_CHECK_TIME = "absence_check_time"
CONF_CONFIRM_FACTOR = "confirm_factor"
CONF_SCAN_TIME = "scan_time"
CONF_STILL_FACTOR = "still_factor"
CONF_WAKE_UP_RANGE_EXTENSION = "wake_up_range_extension"
CONF_CONFIRM_THRESHOLD = "confirm_threshold"
CONF_HOLD_THRESHOLD = "hold_threshold"
CONF_TRIGGER_THRESHOLD = "trigger_threshold"

GATE_COUNT = 16
# Threshold per gate, one table per detection state: trigger for the first movement, confirm to confirm it before
# presence is reported, hold to keep presence, still to find a person sitting still before presence ends; the
# module looks for a still person only up to gate 7
_THRESHOLDS = (
    (CONF_TRIGGER_THRESHOLD, Threshold.THRESHOLD_TRIGGER, GATE_COUNT),
    (CONF_CONFIRM_THRESHOLD, Threshold.THRESHOLD_CONFIRM, GATE_COUNT),
    (CONF_HOLD_THRESHOLD, Threshold.THRESHOLD_HOLD, GATE_COUNT),
    (CONF_STILL_THRESHOLD, Threshold.THRESHOLD_STILL, 8),
)
# The module checks nothing; the range covers every value a calibration gives (highest energy, about 93 dB at most,
# plus a factor of up to 10)
_THRESHOLD_RANGE = {"min_value": 0, "max_value": 103, "step": 1}
CONF_STATUS_REPORTING_FREQUENCY = "status_reporting_frequency"

# The module counts distances in 0.7 m gates and frequencies in tenths of a hertz;
# PARAMETER_SCALES in ld2410s.cpp converts with the same factors
GATE_WIDTH_M = 0.7
FREQUENCY_SCALE = 0.1
# The farthest gate is 1 to 16 and the nearest gate 0 to 15, as the module accepts them
_MAX_DISTANCE_RANGE = {
    "min_value": GATE_WIDTH_M,
    "max_value": 16 * GATE_WIDTH_M,
    "step": GATE_WIDTH_M,
}
_MIN_DISTANCE_RANGE = {
    "min_value": 0,
    "max_value": 15 * GATE_WIDTH_M,
    "step": GATE_WIDTH_M,
}
_FREQUENCY_RANGE = {"min_value": 0.5, "max_value": 8, "step": 0.5}


def _number_schema(device_class: str, unit: str, icon: str) -> cv.Schema:
    return number.number_schema(
        number.ApplyNumber,
        device_class=device_class,
        entity_category=ENTITY_CATEGORY_CONFIG,
        unit_of_measurement=unit,
        icon=icon,
    )


def _threshold_schema() -> cv.Schema:
    return number.number_schema(
        number.ApplyNumber,
        entity_category=ENTITY_CATEGORY_CONFIG,
        unit_of_measurement=UNIT_DECIBEL,
        icon=ICON_SIGNAL,
    )


CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    # Undocumented parameter 0x0001: while nobody is present the module also watches this many gates past the
    # farthest gate
    cv.Optional(CONF_WAKE_UP_RANGE_EXTENSION): number.number_schema(
        number.ApplyNumber,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon="mdi:arrow-expand-right",
    ),
    **{
        cv.Optional(f"gate_{gate}"): cv.Schema(
            {
                cv.Optional(key): _threshold_schema()
                for key, _, gates in _THRESHOLDS
                if gate < gates
            }
        )
        for gate in range(GATE_COUNT)
    },
    # How long the module looks for a person sitting still before it reports no presence
    cv.Optional(CONF_ABSENCE_CHECK_TIME): _number_schema(
        DEVICE_CLASS_DURATION, UNIT_SECOND, ICON_TIMELAPSE
    ),
    # Added by the next calibration to the confirm and still thresholds; changing them changes no threshold now
    cv.Optional(CONF_CONFIRM_FACTOR): _threshold_schema(),
    cv.Optional(CONF_STILL_FACTOR): _threshold_schema(),
    # Kept on this device; the module gets it with the next calibration, so changing it writes nothing
    cv.Optional(CONF_SCAN_TIME): _number_schema(
        DEVICE_CLASS_DURATION, UNIT_SECOND, ICON_TIMELAPSE
    ),
    cv.Optional(CONF_MAX_DISTANCE): _number_schema(
        DEVICE_CLASS_DISTANCE, UNIT_METER, "mdi:arrow-collapse-right"
    ),
    cv.Optional(CONF_MIN_DISTANCE): _number_schema(
        DEVICE_CLASS_DISTANCE, UNIT_METER, "mdi:arrow-collapse-left"
    ),
    cv.Optional(CONF_NO_DELAY): _number_schema(
        DEVICE_CLASS_DURATION, UNIT_SECOND, ICON_TIMELAPSE
    ),
    cv.Optional(CONF_STATUS_REPORTING_FREQUENCY): _number_schema(
        DEVICE_CLASS_FREQUENCY, UNIT_HERTZ, ICON_PULSE
    ),
    cv.Optional(CONF_DISTANCE_REPORTING_FREQUENCY): _number_schema(
        DEVICE_CLASS_FREQUENCY, UNIT_HERTZ, ICON_PULSE
    ),
}


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_LD2410S_PARAMETERS")
    if CONF_WAKE_UP_RANGE_EXTENSION in config:
        cg.add_define("USE_LD2410S_WAKE_UP_EXTENSION")
    if CONF_ABSENCE_CHECK_TIME in config:
        cg.add_define("USE_LD2410S_ABSENCE_CHECK")
    if CONF_CONFIRM_FACTOR in config or CONF_STILL_FACTOR in config:
        cg.add_define("USE_LD2410S_CALIBRATION_FACTORS")
    if CONF_SCAN_TIME in config:
        cg.add_define("USE_LD2410S_CALIBRATION_START")
        preferences.reserve_preferences(1, 2)  # the scan time is kept on this device
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    numbers = number.sub_numbers(config, parent=hub)
    await numbers(
        CONF_MAX_DISTANCE,
        partial(hub.set_number, Parameter.PARAMETER_MAX_DISTANCE),
        apply="control_number(entity, value)",
        **_MAX_DISTANCE_RANGE,
    )
    await numbers(
        CONF_MIN_DISTANCE,
        partial(hub.set_number, Parameter.PARAMETER_MIN_DISTANCE),
        apply="control_number(entity, value)",
        **_MIN_DISTANCE_RANGE,
    )
    await numbers(
        CONF_NO_DELAY,
        partial(hub.set_number, Parameter.PARAMETER_NO_DELAY),
        apply="control_number(entity, value)",
        min_value=1,  # the vendor gives 10 s, but firmware 1.1.1 keeps lower values too
        max_value=120,
        step=1,
    )
    await numbers(
        CONF_STATUS_REPORTING_FREQUENCY,
        partial(hub.set_number, Parameter.PARAMETER_STATUS_FREQUENCY),
        apply="control_number(entity, value)",
        **_FREQUENCY_RANGE,
    )
    await numbers(
        CONF_DISTANCE_REPORTING_FREQUENCY,
        partial(hub.set_number, Parameter.PARAMETER_DISTANCE_FREQUENCY),
        apply="control_number(entity, value)",
        **_FREQUENCY_RANGE,
    )
    await numbers(
        CONF_SCAN_TIME,
        apply="control_scan_time(entity, value)",
        min_value=10,  # the vendor's range; shorter scans see too little and much longer ones never end
        max_value=600,
        step=10,
    )
    await numbers(
        CONF_WAKE_UP_RANGE_EXTENSION,
        partial(hub.set_number, Parameter.PARAMETER_WAKE_UP_RANGE_EXTENSION),
        apply="control_number(entity, value)",
        min_value=0,
        max_value=16,
        step=1,
    )
    await numbers(
        CONF_ABSENCE_CHECK_TIME,
        partial(hub.set_number, Parameter.PARAMETER_ABSENCE_CHECK),
        apply="control_number(entity, value)",
        min_value=1,  # the module's unit is about 1.03 s
        max_value=60,
        step=1,
    )
    for key, parameter in (
        (CONF_CONFIRM_FACTOR, Parameter.PARAMETER_CONFIRM_FACTOR),
        (CONF_STILL_FACTOR, Parameter.PARAMETER_STILL_FACTOR),
    ):
        await numbers(
            key,
            partial(hub.set_number, parameter),
            apply="control_number(entity, value)",
            min_value=0,  # as the trigger and hold factors of the calibration button
            max_value=10,
            step=1,
        )
    gates = [
        (gate, conf)
        for gate in range(GATE_COUNT)
        if (conf := config.get(f"gate_{gate}"))
    ]
    if gates:
        cg.add_define("USE_LD2410S_THRESHOLDS")
    for gate, gate_conf in gates:
        for key, table, _ in _THRESHOLDS:
            if (conf := gate_conf.get(key)) is not None:
                await numbers.create(
                    conf,
                    partial(hub.set_threshold_number, table, gate),
                    apply="control_threshold(entity, value)",
                    **_THRESHOLD_RANGE,
                )
