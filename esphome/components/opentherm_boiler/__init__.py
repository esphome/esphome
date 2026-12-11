from esphome import pins
import esphome.codegen as cg
from esphome.components.const import CONF_OUT_PIN
from esphome.components.esp32 import include_builtin_idf_component
import esphome.config_validation as cv
from esphome.const import CONF_ID, PLATFORM_ESP32
from esphome.types import ConfigType

CODEOWNERS = ["@lboue"]
DOMAIN = "opentherm_boiler"
MULTI_CONF = False

CONF_IN_PIN = "in_pin"
CONF_MIN = "min"
CONF_MAX = "max"
CONF_OPENTHERM_BOILER_ID = "opentherm_boiler_id"
CONF_CH_SETPOINT = "ch_setpoint"
CONF_DHW_PRESENT = "dhw_present"
CONF_MEMBER_ID = "member_id"
CONF_DHW_SETPOINT_BOUNDS = "dhw_setpoint_bounds"
CONF_MAX_CH_SETPOINT_BOUNDS = "max_ch_setpoint_bounds"

opentherm_boiler_ns = cg.esphome_ns.namespace("opentherm_boiler")
OpenthermBoilerHub = opentherm_boiler_ns.class_("OpenthermBoilerHub", cg.Component)


def bounds_schema(default_min: int, default_max: int) -> cv.Schema:
    """Lower and upper bound, in whole °C, of a remote parameter (sent as s8 in ID48/ID49)."""

    def validate(value: ConfigType) -> ConfigType:
        if value[CONF_MIN] >= value[CONF_MAX]:
            raise cv.Invalid(f"'{CONF_MIN}' must be lower than '{CONF_MAX}'")
        return value

    return cv.All(
        cv.Schema(
            {
                cv.Optional(CONF_MIN, default=default_min): cv.int_range(-40, 127),
                cv.Optional(CONF_MAX, default=default_max): cv.int_range(-40, 127),
            }
        ),
        validate,
    )


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenthermBoilerHub),
            cv.Required(CONF_IN_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_OUT_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_DHW_PRESENT, default=False): cv.boolean,
            cv.Optional(CONF_MEMBER_ID, default=0): cv.uint8_t,
            cv.Optional(CONF_DHW_SETPOINT_BOUNDS, default={}): bounds_schema(40, 60),
            cv.Optional(CONF_MAX_CH_SETPOINT_BOUNDS, default={}): bounds_schema(20, 80),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32]),
)


async def to_code(config: ConfigType) -> None:
    include_builtin_idf_component("esp_driver_gptimer")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    await cg.add_pin(var.set_in_pin, config[CONF_IN_PIN])
    await cg.add_pin(var.set_out_pin, config[CONF_OUT_PIN])

    cg.add(var.set_dhw_present(config[CONF_DHW_PRESENT]))
    cg.add(var.set_member_id(config[CONF_MEMBER_ID]))
    dhw = config[CONF_DHW_SETPOINT_BOUNDS]
    cg.add(var.set_dhw_setpoint_bounds(dhw[CONF_MIN], dhw[CONF_MAX]))
    ch = config[CONF_MAX_CH_SETPOINT_BOUNDS]
    cg.add(var.set_max_ch_setpoint_bounds(ch[CONF_MIN], ch[CONF_MAX]))
