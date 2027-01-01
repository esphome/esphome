import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_OUTPUT_ID
from esphome.types import ConfigType

from ..display import CONF_M5STACK_UNIT_LCD_ID, M5StackUnitLCD, m5stack_unit_lcd_ns

M5StackUnitLCDLight = m5stack_unit_lcd_ns.class_(
    "M5StackUnitLCDLight", light.LightOutput
)

CONFIG_SCHEMA = light.light_schema(
    M5StackUnitLCDLight, light.LightType.BRIGHTNESS_ONLY
).extend(
    {
        cv.GenerateID(CONF_M5STACK_UNIT_LCD_ID): cv.use_id(M5StackUnitLCD),
        # The light sets up before the display. Writing the restored level at setup puts it in the
        # panel's boot settings, instead of the display's brightness until the main loop starts.
        cv.Optional(light.CONF_WRITE_ON_SETUP, default=True): cv.boolean,
    }
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await light.register_light(var, config)
    await cg.register_parented(var, config[CONF_M5STACK_UNIT_LCD_ID])
