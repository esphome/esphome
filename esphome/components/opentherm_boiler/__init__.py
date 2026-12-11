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
CONF_OPENTHERM_BOILER_ID = "opentherm_boiler_id"
CONF_CH_SETPOINT = "ch_setpoint"
CONF_DHW_PRESENT = "dhw_present"
CONF_MEMBER_ID = "member_id"

opentherm_boiler_ns = cg.esphome_ns.namespace("opentherm_boiler")
OpenthermBoilerHub = opentherm_boiler_ns.class_("OpenthermBoilerHub", cg.Component)


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenthermBoilerHub),
            cv.Required(CONF_IN_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_OUT_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_DHW_PRESENT, default=False): cv.boolean,
            cv.Optional(CONF_MEMBER_ID, default=0): cv.uint8_t,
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
