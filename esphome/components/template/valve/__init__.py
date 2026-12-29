from esphome import automation
import esphome.codegen as cg
from esphome.components import valve
import esphome.config_validation as cv
from esphome.const import (
    CONF_ASSUMED_STATE,
    CONF_CLOSE_ACTION,
    CONF_CURRENT_OPERATION,
    CONF_DEVICE_CLASS,
    CONF_LAMBDA,
    CONF_OPEN_ACTION,
    CONF_OPTIMISTIC,
    CONF_POSITION,
    CONF_POSITION_ACTION,
    CONF_RESTORE_MODE,
    CONF_STATE,
    CONF_STOP_ACTION,
)

from .. import template_ns

TemplateValve = template_ns.class_("TemplateValve", valve.Valve, cg.Component)

TemplateValveRestoreMode = template_ns.enum("TemplateValveRestoreMode")
RESTORE_MODES = TemplateValveRestoreMode.options(
    "NO_RESTORE", "RESTORE", "RESTORE_AND_CALL", prefix="VALVE_"
)

CONF_HAS_POSITION = "has_position"
CONF_TOGGLE_ACTION = "toggle_action"

CONFIG_SCHEMA = (
    cv.with_visibility(
        valve.valve_schema(TemplateValve),
        cv.Visibility.UI,
        CONF_DEVICE_CLASS,
    )
    .extend(
        {
            cv.Optional(CONF_LAMBDA): cv.returning_lambda,
            cv.Optional(CONF_OPTIMISTIC, default=False): cv.boolean,
            cv.Optional(CONF_ASSUMED_STATE, default=False): cv.boolean,
            cv.Optional(CONF_HAS_POSITION, default=False): cv.boolean,
            cv.Optional(CONF_OPEN_ACTION): automation.validate_automation(single=True),
            cv.Optional(CONF_CLOSE_ACTION): automation.validate_automation(single=True),
            cv.Optional(CONF_STOP_ACTION): automation.validate_automation(single=True),
            cv.Optional(CONF_TOGGLE_ACTION): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_POSITION_ACTION): automation.validate_automation(
                single=True
            ),
            cv.Optional(CONF_RESTORE_MODE, default="NO_RESTORE"): cv.enum(
                RESTORE_MODES, upper=True
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await valve.new_valve(
        config, preferences=config[CONF_RESTORE_MODE] != "NO_RESTORE"
    )
    await cg.register_component(var, config)
    for key, args in (
        (CONF_OPEN_ACTION, []),
        (CONF_CLOSE_ACTION, []),
        (CONF_STOP_ACTION, []),
        (CONF_TOGGLE_ACTION, []),
        (CONF_POSITION_ACTION, [(float, "pos")]),
    ):
        if (conf := config.get(key)) is not None:
            target = await automation.build_trigger_target(args, conf)
            cg.add(getattr(var, f"set_{key}")(target))
    # After the actions, so the lambda may name an action's automation id
    if lambda_config := config.get(CONF_LAMBDA):
        template_ = await cg.process_lambda(
            lambda_config, [], return_type=cg.optional.template(float)
        )
        cg.add(var.set_state_lambda(template_))
    cg.add(
        var.set_has_position(
            CONF_POSITION_ACTION in config or config[CONF_HAS_POSITION]
        )
    )
    cg.add(var.set_optimistic(config[CONF_OPTIMISTIC]))
    cg.add(var.set_assumed_state(config[CONF_ASSUMED_STATE]))
    cg.add(var.set_restore_mode(config[CONF_RESTORE_MODE]))


# CONF_STATE and CONF_POSITION are cv.Exclusive in the schema, so at most
# one is present and both write the position.
automation.register_apply_action(
    "valve.template.publish",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(TemplateValve),
            cv.Exclusive(CONF_STATE, "pos"): cv.templatable(valve.validate_valve_state),
            cv.Exclusive(CONF_POSITION, "pos"): cv.templatable(cv.percentage),
            cv.Optional(CONF_CURRENT_OPERATION): cv.templatable(
                valve.validate_valve_operation
            ),
        }
    ),
    automation.ApplyField(CONF_STATE, "position = {}", cg.float_),
    automation.ApplyField(CONF_POSITION, "position = {}", cg.float_),
    automation.ApplyField(
        CONF_CURRENT_OPERATION, "current_operation = {}", valve.ValveOperation
    ),
    automation.ApplyCall("publish_state()"),
)
