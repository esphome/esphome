import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.motion import MotionComponent

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["i2c", "motion"]
DOMAIN = "bhi260ap"

bhi260ap_ns = cg.esphome_ns.namespace("bhi260ap")
BHI260APComponent = bhi260ap_ns.class_(
    "BHI260APComponent", MotionComponent, i2c.I2CDevice
)

CONFIG_SCHEMA = {}
