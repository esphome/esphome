import esphome.codegen as cg
from esphome.components import light, output
import esphome.config_validation as cv
from esphome.const import CONF_OUTPUT, CONF_OUTPUT_ID
from esphome.types import ConfigType

BinaryLightOutput = cg.esphome_ns.namespace("binary").class_(
    "BinaryLightOutput", light.LightOutput
)

CONFIG_SCHEMA = light.LIGHT_SCHEMA.extend(
    {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(BinaryLightOutput),
        cv.Required(CONF_OUTPUT): cv.use_id(output.BinaryOutput),
    }
)


async def to_code(config: ConfigType) -> None:
    var = await light.new_light(config)
    cg.add(var.set_output(await cg.get_variable(config[CONF_OUTPUT])))
