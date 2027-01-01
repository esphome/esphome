import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CURRENT,
    CONF_SPEED,
    CONF_VOLTAGE,
    ICON_COUNTER,
    ICON_ROTATE_RIGHT,
    STATE_CLASS_MEASUREMENT,
)
from esphome.types import ConfigType

from .. import CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID, MOTOR_KEYS, M5StackUnit4EncoderMotor

CONF_ENCODER = "encoder"

MOTOR_SENSORS_SCHEMA = cv.Schema(
    {
        # Encoder pulses per 20 ms, the unit of the speed target
        cv.Optional(CONF_SPEED): sensor.sensor_schema(
            icon=ICON_ROTATE_RIGHT,
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # Encoder pulses, the unit of the position target
        cv.Optional(CONF_ENCODER): sensor.sensor_schema(
            icon=ICON_COUNTER,
            accuracy_decimals=0,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
    }
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID): cv.use_id(
            M5StackUnit4EncoderMotor
        ),
        # Drawn by the whole unit; there is no current reading per motor
        cv.Optional(CONF_CURRENT): sensor.sensor_schema(
            kind=sensor.CURRENT, accuracy_decimals=2
        ),
        cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
            kind=sensor.VOLTAGE, accuracy_decimals=2
        ),
        **cv.indexed_keys(MOTOR_KEYS, MOTOR_SENSORS_SCHEMA),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors.each(CONF_CURRENT, CONF_VOLTAGE)
    await sensors.indexed(MOTOR_KEYS, CONF_SPEED, CONF_ENCODER, prefix="motor")
