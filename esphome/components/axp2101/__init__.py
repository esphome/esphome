import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@martijnbuts"]
DEPENDENCIES = ["i2c"]
DOMAIN = "axp2101"
MULTI_CONF = True

CONF_AXP2101_ID = "axp2101_id"

axp2101_ns = cg.esphome_ns.namespace("axp2101")
AXP2101Component = axp2101_ns.class_(
    "AXP2101Component", cg.PollingComponent, i2c.I2CDevice
)

AXP2101_CHILD_SCHEMA = cv.Schema(
    {cv.GenerateID(CONF_AXP2101_ID): cv.use_id(AXP2101Component)}
)
AXP2101StatusRegisters = axp2101_ns.class_("AXP2101StatusRegisters")
# STATUS1 and STATUS2, read on each update
STATUS_PUBLISHER = cg.HubFunction(
    "status",
    cg.void,
    [(AXP2101StatusRegisters.const_ref(), "status")],
    define="USE_AXP2101_STATUS_PUBLISHER",
)
STATUS = STATUS_PUBLISHER.param("status")
REG_STATUS1 = 0
REG_STATUS2 = 1

CONFIG_SCHEMA = (
    cv.Schema({cv.GenerateID(): cv.declare_id(AXP2101Component)})
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x34))
)


async def to_code(config: ConfigType) -> None:
    await i2c.new_i2c_component(config)
