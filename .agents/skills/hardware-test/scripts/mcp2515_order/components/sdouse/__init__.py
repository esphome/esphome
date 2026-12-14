"""Test-only: compile the canopen SDO client for C++ lambdas (canopen.enable_sdo_client())."""

from esphome.components import canopen
import esphome.config_validation as cv
from esphome.types import ConfigType

DEPENDENCIES = ["canopen"]
DOMAIN = "sdouse"

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    canopen.enable_sdo_client()
