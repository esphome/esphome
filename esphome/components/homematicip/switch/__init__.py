from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from .. import (
    CONF_CHILD_LOCK,
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    KIND_RELAY,
    KIND_THERMOSTAT,
    SETTING_PUBLISHER,
    SETTING_VALUE,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    get_setting,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

TYPE_RELAY = "relay"

HomematicIPSwitch = homematicip_ns.class_("HomematicIPSwitch", switch.Switch)

# The device keeps its state, so there is nothing to restore
CONFIG_SCHEMA = cv.typed_schema(
    {
        TYPE_RELAY: switch.switch_schema(
            HomematicIPSwitch, default_restore_mode="DISABLED"
        ).extend(DEVICE_SCHEMA),
        CONF_CHILD_LOCK: switch.switch_schema(
            switch.ApplySwitch,
            default_restore_mode="DISABLED",
            entity_category=ENTITY_CATEGORY_CONFIG,
        ).extend(DEVICE_SCHEMA),
    },
    default_type=TYPE_RELAY,
    lower=True,
)


_KINDS = {TYPE_RELAY: KIND_RELAY, CONF_CHILD_LOCK: KIND_THERMOSTAT}


def _final_validate(config: ConfigType) -> None:
    final_validate_kind(_KINDS[config[CONF_TYPE]])(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    if config[CONF_TYPE] == TYPE_RELAY:
        var = await switch.new_switch(config, device)
        STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))
        return
    setting = get_setting(device, CONF_CHILD_LOCK)
    # It does not publish, as the device confirms the new value
    var = await switch.sub_switches(config, parent=setting).create(
        config, None, apply="set(state)"
    )
    SETTING_PUBLISHER.add(setting, parent_ref(var).publish_state(SETTING_VALUE != 0))
