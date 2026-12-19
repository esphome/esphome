from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import output
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PIN, CONF_TURN_OFF_ACTION, CONF_TURN_ON_ACTION
from esphome.types import ConfigType

DEPENDENCIES = []


sigma_delta_output_ns = cg.esphome_ns.namespace("sigma_delta_output")
SigmaDeltaOutput = sigma_delta_output_ns.class_(
    "SigmaDeltaOutput", output.FloatOutput, cg.PollingComponent
)

CONF_STATE_CHANGE_ACTION = "state_change_action"

CONFIG_SCHEMA = cv.All(
    output.FLOAT_OUTPUT_SCHEMA.extend(cv.polling_component_schema("60s")).extend(
        {
            cv.Required(CONF_ID): cv.declare_id(SigmaDeltaOutput),
            cv.Optional(CONF_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_STATE_CHANGE_ACTION): automation.validate_automation(
                single=True
            ),
            cv.Inclusive(
                CONF_TURN_ON_ACTION,
                "on_off",
                f"{CONF_TURN_ON_ACTION} and {CONF_TURN_OFF_ACTION} must both be defined",
            ): automation.validate_automation(single=True),
            cv.Inclusive(
                CONF_TURN_OFF_ACTION,
                "on_off",
                f"{CONF_TURN_ON_ACTION} and {CONF_TURN_OFF_ACTION} must both be defined",
            ): automation.validate_automation(single=True),
        }
    ),
)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await output.register_output(var, config)

    await cg.add_pin(var.set_pin, config.get(CONF_PIN))

    # Registered in this order so state_change_action runs before turn_on_action and turn_off_action
    for key, args, forwarder in (
        (CONF_STATE_CHANGE_ACTION, [(bool, "state")], None),
        (CONF_TURN_ON_ACTION, [], automation.TriggerOnTrueForwarder),
        (CONF_TURN_OFF_ACTION, [], automation.TriggerOnFalseForwarder),
    ):
        if (conf := config.get(key)) is not None:
            cg.add_define("USE_SIGMA_DELTA_OUTPUT_STATE_CALLBACK")
            await automation.build_callback_automation(
                var, "add_on_state_callback", args, conf, forwarder=forwarder
            )
