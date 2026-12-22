import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.motion import MotionComponent

CODEOWNERS = ["@raetha"]
DOMAIN = "icm426xx"

CONF_ICM426XX_ID = "icm426xx_id"
#  C++ namespace / class
icm426xx_ns = cg.esphome_ns.namespace("icm426xx")
ICM426xxComponent = icm426xx_ns.class_(
    "ICM426xxComponent", MotionComponent, i2c.I2CDevice
)
