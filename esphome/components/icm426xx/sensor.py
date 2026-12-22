from esphome.components.motion import (
    temperature_sensor_schema,
    temperature_sensor_to_code,
)
from esphome.types import ConfigType

from . import CONF_ICM426XX_ID, ICM426xxComponent

CONFIG_SCHEMA = temperature_sensor_schema(CONF_ICM426XX_ID, ICM426xxComponent)


async def to_code(config: ConfigType) -> None:
    await temperature_sensor_to_code(config, CONF_ICM426XX_ID)
