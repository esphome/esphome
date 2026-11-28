"""PDO user for the canopen build tests: PDOs have no YAML option, so without it the targets never build them.

Loaded through the packages next to it (pdo.yaml, pdo_no_storage.yaml), which some canopen build tests include.
"""

import esphome.codegen as cg
from esphome.components import canopen
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_STORAGE

DEPENDENCIES = ["canopen"]

canopen_pdo_test_ns = cg.esphome_ns.namespace("canopen_pdo_test")
CANopenPdoTest = canopen_pdo_test_ns.class_("CANopenPdoTest", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(CANopenPdoTest),
        cv.Required(canopen.CONF_CANOPEN_ID): cv.use_id(canopen.CANopenComponent),
        # enable_pdo(storage=...): the parameter storage (0x1010 / 0x1011) or not
        cv.Optional(CONF_STORAGE, default=True): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config):
    canopen.require_node_id(config[canopen.CONF_CANOPEN_ID], "canopen_pdo_test")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    var = cg.new_Pvariable(config[CONF_ID], hub)
    await cg.register_component(var, config)
    canopen.enable_pdo(storage=config[CONF_STORAGE])
