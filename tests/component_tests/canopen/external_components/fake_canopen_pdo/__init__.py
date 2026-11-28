"""PDO user for the canopen tests: canopen.enable_pdo() without a node of its own (see test_codegen_errors)."""

from esphome.components import canopen
import esphome.config_validation as cv

DEPENDENCIES = ["canopen"]

CONFIG_SCHEMA = cv.Schema(
    {cv.GenerateID(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent)}
)


async def to_code(config):
    canopen.enable_pdo()
