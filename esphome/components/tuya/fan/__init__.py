import esphome.codegen as cg
from esphome.components import fan
import esphome.config_validation as cv
from esphome.const import CONF_OPTIMISTIC, CONF_SPEED_COUNT, CONF_SWITCH_DATAPOINT
import esphome.final_validate as fv

from .. import CONF_SEND_ONLY, CONF_TUYA_ID, Tuya, hub_is_send_only, tuya_ns

DEPENDENCIES = ["tuya"]

CONF_SPEED_DATAPOINT = "speed_datapoint"
CONF_OSCILLATION_DATAPOINT = "oscillation_datapoint"
CONF_DIRECTION_DATAPOINT = "direction_datapoint"

TuyaFan = tuya_ns.class_("TuyaFan", cg.Component, fan.Fan)

CONFIG_SCHEMA = cv.All(
    fan.fan_schema(TuyaFan)
    .extend(
        {
            cv.GenerateID(CONF_TUYA_ID): cv.use_id(Tuya),
            cv.Optional(CONF_OSCILLATION_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_SPEED_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_SWITCH_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_DIRECTION_DATAPOINT): cv.uint8_t,
            cv.Optional(CONF_SPEED_COUNT, default=3): cv.int_range(min=1, max=256),
            # no default: not set is told apart from false, a send_only hub makes it true
            cv.Optional(CONF_OPTIMISTIC): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    cv.has_at_least_one_key(CONF_SPEED_DATAPOINT, CONF_SWITCH_DATAPOINT),
)


def _final_validate(config):
    if config.get(CONF_OPTIMISTIC) is not False:
        return
    hub = fv.get_declaring_config(config[CONF_TUYA_ID])
    if isinstance(hub, dict) and hub.get(CONF_SEND_ONLY):
        raise cv.Invalid(
            f"{CONF_OPTIMISTIC}: false cannot be used with a {CONF_SEND_ONLY} hub, "
            "the MCU never reports a state",
            path=[CONF_OPTIMISTIC],
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    parent = await cg.get_variable(config[CONF_TUYA_ID])

    var = await cg.new_component(config, parent, config[CONF_SPEED_COUNT])
    await fan.register_fan(var, config)

    cg.add_optional(var.set_speed_id, config.get(CONF_SPEED_DATAPOINT))
    cg.add_optional(var.set_switch_id, config.get(CONF_SWITCH_DATAPOINT))
    cg.add_optional(var.set_oscillation_id, config.get(CONF_OSCILLATION_DATAPOINT))
    cg.add_optional(var.set_direction_id, config.get(CONF_DIRECTION_DATAPOINT))
    optimistic = config.get(CONF_OPTIMISTIC)
    if optimistic is None:
        optimistic = hub_is_send_only(config[CONF_TUYA_ID])
    cg.add(var.set_optimistic(optimistic))
