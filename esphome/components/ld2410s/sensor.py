import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_DISTANCE,
    CONF_ENERGY,
    DEVICE_CLASS_DISTANCE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_MOTION_SENSOR,
    ICON_PERCENT,
    ICON_SIGNAL,
    ICON_SIGNAL_DISTANCE_VARIANT,
    ICON_TIMELAPSE,
    STATE_CLASS_MEASUREMENT,
    UNIT_CENTIMETER,
    UNIT_DECIBEL,
    UNIT_PERCENT,
)
from esphome.types import ConfigType

from . import (
    CONF_DETECTION_STATE,
    CONF_LD2410S_ID,
    STANDARD_OUTPUT_DEFINE,
    LD2410SComponent,
)

DEPENDENCIES = ["ld2410s"]

CONF_ABSENCE_CHECK_PROGRESS = "absence_check_progress"
CONF_CALIBRATION_PROGRESS = "calibration_progress"
CONF_HOLD_REMAINING = "hold_remaining"
CONF_TARGET_GATE = "target_gate"

GATE_COUNT = 16

CONFIG_SCHEMA = {
    cv.GenerateID(CONF_LD2410S_ID): cv.use_id(LD2410SComponent),
    cv.Optional(CONF_DISTANCE): sensor.sensor_schema(
        unit_of_measurement=UNIT_CENTIMETER,
        icon=ICON_SIGNAL_DISTANCE_VARIANT,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DISTANCE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # Also a calibration started from the vendor's tool
    cv.Optional(CONF_CALIBRATION_PROGRESS): sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        icon=ICON_PERCENT,
        accuracy_decimals=0,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # 0 clear, 1 presence check, 2 presence, 3 absence check
    cv.Optional(CONF_DETECTION_STATE): sensor.sensor_schema(
        icon=ICON_MOTION_SENSOR,
        accuracy_decimals=0,
    ),
    # Gate of the target, from standard and engineering frames
    cv.Optional(CONF_TARGET_GATE): sensor.sensor_schema(
        icon=ICON_SIGNAL_DISTANCE_VARIANT,
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    # Seconds the module still keeps presence without a new movement, from engineering frames
    cv.Optional(CONF_HOLD_REMAINING): sensor.sensor_schema(
        kind=sensor.DURATION_S,
        icon=ICON_TIMELAPSE,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # How far the absence check has come, from engineering frames
    cv.Optional(CONF_ABSENCE_CHECK_PROGRESS): sensor.sensor_schema(
        kind=sensor.PERCENT,
        icon=ICON_PERCENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # Energy in dB of every new standard or engineering frame, on the scale of the gate thresholds
    **{
        cv.Optional(f"gate_{gate}"): cv.Schema(
            {
                cv.Optional(CONF_ENERGY): sensor.sensor_schema(
                    unit_of_measurement=UNIT_DECIBEL,
                    icon=ICON_SIGNAL,
                    accuracy_decimals=0,
                    state_class=STATE_CLASS_MEASUREMENT,
                    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
                )
            }
        )
        for gate in range(GATE_COUNT)
    },
}


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_LD2410S_ID])
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_DISTANCE, hub.set_distance_sensor)
    await sensors(CONF_CALIBRATION_PROGRESS, hub.set_calibration_progress_sensor)
    if any(
        key in config
        for key in (
            CONF_DETECTION_STATE,
            CONF_TARGET_GATE,
            CONF_HOLD_REMAINING,
            CONF_ABSENCE_CHECK_PROGRESS,
        )
    ):
        cg.add_define(STANDARD_OUTPUT_DEFINE)
    await sensors(CONF_DETECTION_STATE, hub.set_detection_state_sensor)
    await sensors(CONF_TARGET_GATE, hub.set_target_gate_sensor)
    await sensors(CONF_HOLD_REMAINING, hub.set_hold_remaining_sensor)
    await sensors(CONF_ABSENCE_CHECK_PROGRESS, hub.set_absence_check_progress_sensor)
    for gate in range(GATE_COUNT):
        if (conf := config.get(f"gate_{gate}", {}).get(CONF_ENERGY)) is not None:
            cg.add_define(STANDARD_OUTPUT_DEFINE)
            cg.add(hub.set_energy_sensor(gate, await sensor.new_sensor(conf)))
