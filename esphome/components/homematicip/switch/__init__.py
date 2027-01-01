from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from .. import (
    CONF_CHILD_LOCK,
    CONF_HOMEMATICIP_DEVICE_ID,
    CONF_RANGE_EXTENDER,
    CONF_TURN_ON_AFTER_POWER_FAILURE,
    DEVICE_SCHEMA,
    KIND_RELAY,
    KIND_THERMOSTAT,
    MODEL_PLUG,
    SETTING_PUBLISHER,
    SETTING_VALUE,
    STATUS,
    STATUS_PUBLISHER,
    TYPE_RELAY,
    final_validate_kind,
    final_validate_model,
    get_setting,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

HomematicIPSwitch = homematicip_ns.class_("HomematicIPSwitch", switch.Switch)

# What each setting stores for on and off
_SETTING_CALLS = {
    CONF_CHILD_LOCK: "set(state)",
    CONF_RANGE_EXTENDER: "set(state)",
    CONF_TURN_ON_AFTER_POWER_FAILURE: "set(state ? 2 : 0)",
}
_SETTING_SCHEMA = switch.switch_schema(
    switch.ApplySwitch,
    default_restore_mode="DISABLED",
    entity_category=ENTITY_CATEGORY_CONFIG,
).extend(DEVICE_SCHEMA)

# The device keeps its state, so there is nothing to restore
CONFIG_SCHEMA = cv.typed_schema(
    {
        TYPE_RELAY: switch.switch_schema(
            HomematicIPSwitch, default_restore_mode="DISABLED"
        ).extend(DEVICE_SCHEMA),
        **dict.fromkeys(_SETTING_CALLS, _SETTING_SCHEMA),
    },
    default_type=TYPE_RELAY,
    lower=True,
)


_VALIDATORS = {
    TYPE_RELAY: final_validate_kind(KIND_RELAY),
    CONF_CHILD_LOCK: final_validate_kind(KIND_THERMOSTAT),
    CONF_RANGE_EXTENDER: final_validate_model(MODEL_PLUG),
    CONF_TURN_ON_AFTER_POWER_FAILURE: final_validate_model(MODEL_PLUG),
}


def _final_validate(config: ConfigType) -> None:
    _VALIDATORS[config[CONF_TYPE]](config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    if config[CONF_TYPE] == TYPE_RELAY:
        var = await switch.new_switch(config, device)
        STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))
        return
    setting = get_setting(device, config[CONF_TYPE])
    # It does not publish, as the device confirms the new value
    var = await switch.sub_switches(config, parent=setting).create(
        config, None, apply=_SETTING_CALLS[config[CONF_TYPE]]
    )
    SETTING_PUBLISHER.add(setting, parent_ref(var).publish_state(SETTING_VALUE != 0))
    if config[CONF_TYPE] == CONF_RANGE_EXTENDER:
        cg.add_define("USE_HOMEMATICIP_ROUTER")
        # The hub uses it as soon as the plug confirms the setting
        SETTING_PUBLISHER.add(
            setting, parent_ref(device).set_can_route(SETTING_VALUE != 0)
        )
