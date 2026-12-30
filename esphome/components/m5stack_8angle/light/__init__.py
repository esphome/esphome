import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.const import CONF_CHANNEL, CONF_ID, CONF_LED, CONF_OUTPUT_ID, CONF_TYPE
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_M5STACK_8ANGLE_ID,
    CONF_VIRTUAL_LIGHTS,
    DOMAIN,
    M5Stack8AngleComponent,
    m5stack_8angle_ns,
)

M5Stack8AngleLightsComponent = m5stack_8angle_ns.class_(
    "M5Stack8AngleLightOutput",
    light.AddressableLight,
)
M5Stack8AngleRGBChannelLight = m5stack_8angle_ns.class_(
    "M5Stack8AngleRGBChannelLightOutput",
    light.LightOutput,
)


RGB_SCHEMA = cv.All(
    light.light_schema(
        M5Stack8AngleLightsComponent, light.LightType.ADDRESSABLE
    ).extend(
        {
            cv.GenerateID(CONF_M5STACK_8ANGLE_ID): cv.use_id(M5Stack8AngleComponent),
        }
    )
)
RGB_CHANNEL_SCHEMA = light.light_schema(
    M5Stack8AngleRGBChannelLight, light.LightType.RGB
).extend(
    {
        cv.GenerateID(CONF_M5STACK_8ANGLE_ID): cv.use_id(M5Stack8AngleComponent),
        cv.Required(CONF_LED): cv.int_range(min=1, max=9),
    }
)


AngleLight = m5stack_8angle_ns.class_("AngleLight", light.LightOutput)
VirtualLightState = m5stack_8angle_ns.class_("VirtualLightState", light.LightState)
VIRTUAL_SCHEMA = light.light_schema(AngleLight, light.LightType.BRIGHTNESS_ONLY).extend(
    {
        cv.GenerateID(CONF_ID): cv.declare_id(VirtualLightState),
        cv.GenerateID(CONF_M5STACK_8ANGLE_ID): cv.use_id(M5Stack8AngleComponent),
        cv.Required(CONF_CHANNEL): cv.int_range(min=1, max=8),
    }
)
CONFIG_SCHEMA = cv.typed_schema(
    {"rgb": RGB_SCHEMA, "rgb_channel": RGB_CHANNEL_SCHEMA, "virtual": VIRTUAL_SCHEMA},
    default_type="rgb",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_M5STACK_8ANGLE_ID])
    if config[CONF_TYPE] == "virtual":
        hub_config = fv.get_declaring_config(
            config[CONF_M5STACK_8ANGLE_ID], CORE.config
        )
        controller = await cg.get_variable(hub_config[CONF_VIRTUAL_LIGHTS][CONF_ID])
        var = cg.new_Pvariable(config[CONF_OUTPUT_ID], controller)
        cg.add(controller.set_channel(config[CONF_CHANNEL] - 1, var))
        await light.register_light(var, config)
        return
    cg.add_define("USE_M5STACK_8ANGLE_RGB")
    if config[CONF_TYPE] == "rgb_channel":
        lights = cg.new_Pvariable(config[CONF_OUTPUT_ID], config[CONF_LED] - 1)
        await light.register_light(lights, config)
        cg.add(lights.set_parent(hub))
        return
    lights = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await light.register_light(lights, config)
    await cg.register_component(lights, config)
    cg.add(lights.set_parent(hub))


def _validate_light_mode(config: ConfigType) -> ConfigType:
    if config[CONF_TYPE] == "virtual":
        hub = fv.get_declaring_config(config[CONF_M5STACK_8ANGLE_ID])
        if CONF_VIRTUAL_LIGHTS not in hub:
            raise cv.Invalid("Enable virtual_lights on the parent m5stack_8angle hub")
        entries = fv.platform_entries(
            domain="light",
            platform=DOMAIN,
            match={
                CONF_M5STACK_8ANGLE_ID: config[CONF_M5STACK_8ANGLE_ID],
                CONF_CHANNEL: config[CONF_CHANNEL],
            },
        )
        if len(entries) > 1:
            raise cv.Invalid(
                "Each channel can only be assigned to one virtual light per Unit 8Angle"
            )
        return config

    entries = fv.platform_entries(
        domain="light",
        platform=DOMAIN,
        match={CONF_M5STACK_8ANGLE_ID: config[CONF_M5STACK_8ANGLE_ID]},
    )
    rgb_entries = [entry for entry in entries if entry.get(CONF_TYPE, "rgb") == "rgb"]
    rgb_channel_entries = [
        entry for entry in entries if entry.get(CONF_TYPE) == "rgb_channel"
    ]
    if rgb_entries and rgb_channel_entries:
        raise cv.Invalid(
            "RGB lights and RGB channel lights cannot be used together on the same Unit 8Angle"
        )
    if config[CONF_TYPE] == "rgb_channel":
        led_entries = [
            entry
            for entry in rgb_channel_entries
            if entry[CONF_LED] == config[CONF_LED]
        ]
        if len(led_entries) > 1:
            raise cv.Invalid(
                "Each LED can only be assigned to one RGB channel light per Unit 8Angle"
            )
    return config


FINAL_VALIDATE_SCHEMA = _validate_light_mode
