"""Test-only: declare the OD entries YAML lambdas add (canopen.request_od())."""

from esphome.components import canopen
import esphome.config_validation as cv
from esphome.types import ConfigType

DEPENDENCIES = ["canopen"]
DOMAIN = "odreq"
MULTI_CONF = True

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
        cv.Optional("vars", default=0): cv.int_range(0, 64),
        cv.Optional("handlers", default=0): cv.int_range(0, 64),
    }
)


async def to_code(config: ConfigType) -> None:
    canopen.request_od(
        config[canopen.CONF_CANOPEN_ID],
        vars=config["vars"],
        handlers=config["handlers"],
    )
