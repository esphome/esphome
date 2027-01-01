from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    KIND_THERMOSTAT,
    REQUIRED_SETTINGS,
    SETTING_PUBLISHER,
    SETTING_VALUE,
    final_validate_kind,
    get_setting,
)

DEPENDENCIES = ["homematicip"]

_SETTINGS = REQUIRED_SETTINGS[KIND_THERMOSTAT]

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(key): select.select_schema(
                select.ApplySelect, entity_category=ENTITY_CATEGORY_CONFIG
            )
            for key in _SETTINGS
        }
    ).extend(DEVICE_SCHEMA),
    cv.has_at_least_one_key(*_SETTINGS),
)
FINAL_VALIDATE_SCHEMA = final_validate_kind(KIND_THERMOSTAT)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    for key, options in _SETTINGS.items():
        if key not in config:
            continue
        setting = get_setting(device, key)
        # It does not publish, as the device confirms the new value
        var = await select.sub_selects(config, parent=setting)(
            key,
            None,
            options=[option.replace("_", " ").capitalize() for option in options],
            apply="set(index)",
        )
        SETTING_PUBLISHER.add(setting, parent_ref(var).publish_state(SETTING_VALUE))
