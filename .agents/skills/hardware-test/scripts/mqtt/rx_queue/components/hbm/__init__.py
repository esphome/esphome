import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

DOMAIN = "hbm"
DEPENDENCIES = ["mqtt"]
hbm_ns = cg.esphome_ns.namespace("hbm")
HeapBurstMonitor = hbm_ns.class_("HeapBurstMonitor", cg.Component)

CONFIG_SCHEMA = cv.Schema({cv.GenerateID(): cv.declare_id(HeapBurstMonitor)}).extend(
    cv.COMPONENT_SCHEMA
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
