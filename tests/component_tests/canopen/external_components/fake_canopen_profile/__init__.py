"""Profile component for the canopen tests: one other node, through canopen.register_node()."""

import esphome.codegen as cg
from esphome.components import canopen
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["canopen"]
DOMAIN = "fake_canopen_profile"
MULTI_CONF = True

CONF_HEARTBEAT_TIMEOUT = "heartbeat_timeout"
CONF_PDO_STORAGE = "pdo_storage"
CONF_RPDOS = "rpdos"
CONF_TPDOS = "tpdos"

ns = cg.esphome_ns.namespace("fake_canopen_profile")
FakeProfile = ns.class_("FakeProfile", cg.Component, canopen.CANopenNode)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FakeProfile),
            # not canopen.UINT16_MS: register_node() checks the range itself
            cv.Optional(CONF_HEARTBEAT_TIMEOUT): cv.positive_time_period_milliseconds,
            # request_pdos(storage=True): 0x1010 / 0x1011
            cv.Optional(CONF_PDO_STORAGE, default=False): cv.boolean,
            # request_pdos() counts; the hub's table holds the most any profile asks for
            cv.Optional(CONF_RPDOS, default=1): cv.int_,
            cv.Optional(CONF_TPDOS, default=1): cv.int_,
        }
    )
    .extend(canopen.CANOPEN_NODE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)
FINAL_VALIDATE_SCHEMA = canopen.final_validate_canopen_node


async def to_code(config):
    hub = await cg.get_variable(config[canopen.CONF_CANOPEN_ID])
    var = cg.new_Pvariable(config[CONF_ID], hub, config[canopen.CONF_NODE_ID])
    await cg.register_component(var, config)
    # our own PDOs (e.g. for process data the profile publishes)
    canopen.request_pdos(
        config[canopen.CONF_CANOPEN_ID],
        rpdos=config[CONF_RPDOS],
        tpdos=config[CONF_TPDOS],
        storage=config[CONF_PDO_STORAGE],
    )
    # one record of two subs with a handler; summed over the profiles of a hub
    canopen.request_od(
        config[canopen.CONF_CANOPEN_ID], records=1, record_subs=2, handlers=1
    )
    await canopen.register_node(
        var,
        config,
        sdo=True,
        nmt=True,
        heartbeat_timeout=config.get(CONF_HEARTBEAT_TIMEOUT),
    )
