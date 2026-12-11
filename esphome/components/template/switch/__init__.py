from esphome import automation
import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import (
    CONF_ASSUMED_STATE,
    CONF_DEVICE_CLASS,
    CONF_ID,
    CONF_LAMBDA,
    CONF_OPTIMISTIC,
    CONF_STATE,
    CONF_TURN_OFF_ACTION,
    CONF_TURN_ON_ACTION,
)

from .. import WIZARD_ROLE_SCHEMA, register_wizard_role, template_ns

TemplateSwitch = template_ns.class_("TemplateSwitch", switch.Switch, cg.Component)


def validate(config):
    if (
        not config[CONF_OPTIMISTIC]
        and CONF_TURN_ON_ACTION not in config
        and CONF_TURN_OFF_ACTION not in config
    ):
        raise cv.Invalid(
            "Either optimistic mode must be enabled, or turn_on_action or turn_off_action must be set, "
            "to handle the switch being set."
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.with_visibility(
        switch.switch_schema(TemplateSwitch),
        cv.Visibility.UI,
        CONF_DEVICE_CLASS,
    )
    .extend(
        {
            cv.Optional(CONF_LAMBDA): cv.returning_lambda,
            cv.Optional(CONF_OPTIMISTIC, default=False): cv.boolean,
            cv.Optional(CONF_ASSUMED_STATE, default=False): cv.boolean,
            cv.Optional(CONF_TURN_OFF_ACTION): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_TURN_ON_ACTION): automation.validate_automation(
                single=True
            ),
        }
    )
    .extend(WIZARD_ROLE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA),
    validate,
    register_wizard_role,
)


async def to_code(config):
    var = await switch.new_switch(config)
    await cg.register_component(var, config)

    if CONF_LAMBDA in config:
        template_ = await cg.process_lambda(
            config[CONF_LAMBDA], [], return_type=cg.optional.template(bool)
        )
        cg.add(var.set_state_lambda(template_))
    # write_state() records each as the previous action before it is triggered, so a stop ends it
    if (conf := config.get(CONF_TURN_OFF_ACTION)) is not None:
        cg.add(
            var.set_turn_off_action(
                await automation.build_trigger_target([], conf, stoppable=True)
            )
        )
    if (conf := config.get(CONF_TURN_ON_ACTION)) is not None:
        cg.add(
            var.set_turn_on_action(
                await automation.build_trigger_target([], conf, stoppable=True)
            )
        )
    # optimistic_ and assumed_state_ are false in C++; only emit setters to turn them on.
    if config[CONF_OPTIMISTIC]:
        cg.add(var.set_optimistic(True))
    if config[CONF_ASSUMED_STATE]:
        cg.add(var.set_assumed_state(True))


automation.register_apply_action(
    "switch.template.publish",
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(switch.Switch),
            cv.Required(CONF_STATE): cv.templatable(cv.boolean),
        }
    ),
    automation.ApplyField(CONF_STATE, "publish_state", cg.bool_),
)
