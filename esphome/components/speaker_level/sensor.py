import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_SOUND_PRESSURE,
    STATE_CLASS_MEASUREMENT,
    UNIT_DECIBEL,
)
from esphome.types import ConfigType

from . import CONF_SPEAKER_LEVEL_ID, SpeakerLevel

CONF_PEAK = "peak"
CONF_RMS = "rms"

_LEVEL_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_DECIBEL,
    accuracy_decimals=1,
    device_class=DEVICE_CLASS_SOUND_PRESSURE,
    state_class=STATE_CLASS_MEASUREMENT,
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_SPEAKER_LEVEL_ID): cv.use_id(SpeakerLevel),
            cv.Optional(CONF_PEAK): _LEVEL_SCHEMA,
            cv.Optional(CONF_RMS): _LEVEL_SCHEMA,
        }
    ),
    cv.has_at_least_one_key(CONF_PEAK, CONF_RMS),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_SPEAKER_LEVEL_ID])
    sensors = sensor.sub_sensors(config)
    await sensors(CONF_PEAK, hub.set_peak_sensor)
    await sensors(CONF_RMS, hub.set_rms_sensor)
