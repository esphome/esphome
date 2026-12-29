import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]
DOMAIN = "pca9635"
MULTI_CONF = True
CODEOWNERS = ["@mrangics"]

pca9635_ns = cg.esphome_ns.namespace("pca9635")
PCA9635Component = pca9635_ns.class_("PCA9635Component", cg.Component, i2c.I2CDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PCA9635Component),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x60))
)


async def to_code(config: ConfigType) -> None:
    await i2c.new_i2c_component(config)
