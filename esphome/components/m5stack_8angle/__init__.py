import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_UPDATE_INTERVAL
import esphome.final_validate as fv
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]
CODEOWNERS = ["@rnauber", "@allen1279960730"]
DOMAIN = "m5stack_8angle"
MULTI_CONF = True

CONF_M5STACK_8ANGLE_ID = "m5stack_8angle_id"

m5stack_8angle_ns = cg.esphome_ns.namespace("m5stack_8angle")
M5Stack8AngleComponent = m5stack_8angle_ns.class_(
    "M5Stack8AngleComponent",
    i2c.I2CDevice,
    cg.Component,
)

CONF_VIRTUAL_LIGHTS = "virtual_lights"
VirtualLights = m5stack_8angle_ns.class_("VirtualLights", cg.Component)

AnalogBits = m5stack_8angle_ns.enum("AnalogBits")


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(M5Stack8AngleComponent),
        cv.Optional(CONF_VIRTUAL_LIGHTS): cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(VirtualLights),
                # Start-to-start target; sampling a cycle can take longer than this.
                cv.Optional(
                    CONF_UPDATE_INTERVAL, default="50ms"
                ): cv.positive_time_period_milliseconds,
            }
        ).extend(cv.COMPONENT_SCHEMA),
    }
).extend(i2c.i2c_device_schema(0x43))


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)
    if virtual := config.get(CONF_VIRTUAL_LIGHTS):
        cg.add_define("USE_M5STACK_8ANGLE_VIRTUAL_LIGHTS")
        cg.add(var.set_virtual_lights_enabled())
        controller = cg.new_Pvariable(virtual[CONF_ID], var)
        await cg.register_component(controller, virtual)
        cg.add(
            controller.set_update_interval(
                virtual[CONF_UPDATE_INTERVAL].total_milliseconds
            )
        )


def _validate_mode(config: ConfigType) -> None:
    if CONF_VIRTUAL_LIGHTS in config:
        if not fv.platform_entries(
            domain="light",
            platform=DOMAIN,
            match={CONF_M5STACK_8ANGLE_ID: config[CONF_ID], "type": "virtual"},
        ):
            raise cv.Invalid("virtual_lights requires at least one virtual light")
        for domain in ("sensor", "binary_sensor", "light"):
            entries = fv.platform_entries(
                domain=domain,
                platform=DOMAIN,
                match={CONF_M5STACK_8ANGLE_ID: config[CONF_ID]},
            )
            if any(
                domain != "light" or entry.get("type", "rgb") != "virtual"
                for entry in entries
            ):
                raise cv.Invalid(
                    "Virtual lights require exclusive access to this Unit 8Angle"
                )


FINAL_VALIDATE_SCHEMA = _validate_mode
