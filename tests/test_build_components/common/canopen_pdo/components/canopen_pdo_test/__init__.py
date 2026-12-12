"""PDO user for the canopen build tests: PDOs have no YAML option, so without it the targets never build them.

Loaded through the package next to it (pdo.yaml), which some canopen build tests include.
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
        # request_pdos(storage=...): the parameter storage (0x1010 / 0x1011) or not
        cv.Optional(CONF_STORAGE, default=False): cv.boolean,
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
    # canopen_pdo_test.cpp: TPDO 0 and RPDO 0, 0x2100 / 0x2101 with handlers
    canopen.request_pdos(
        config[canopen.CONF_CANOPEN_ID], rpdos=1, tpdos=1, storage=config[CONF_STORAGE]
    )
    canopen.request_od(config[canopen.CONF_CANOPEN_ID], vars=2, handlers=2)
