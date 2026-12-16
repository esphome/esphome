import esphome.codegen as cg
from esphome.components import ble_client
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["ble_client"]
ns = cg.esphome_ns.namespace("notelog")
NoteLog = ns.class_("NoteLog", cg.Component, ble_client.BLEClientNode)

CONFIG_SCHEMA = (
    cv.Schema({cv.GenerateID(): cv.declare_id(NoteLog)})
    .extend(cv.COMPONENT_SCHEMA)
    .extend(ble_client.BLE_CLIENT_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await ble_client.register_ble_node(var, config)
