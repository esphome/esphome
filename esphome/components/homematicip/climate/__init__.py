from esphome import preferences
from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import climate, number, select, switch
import esphome.config_validation as cv
from esphome.const import (
    CONF_INITIAL_OPTION,
    CONF_TEMPERATURE_OFFSET,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_CONFIG,
    UNIT_CELSIUS,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    DOMAIN,
    SETTING_PUBLISHER,
    SETTING_SCHEMA,
    SETTING_VALUE,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
    new_setting,
)

AUTO_LOAD = ["number", "select", "switch"]
DEPENDENCIES = ["homematicip"]

CONF_CHILD_LOCK = "child_lock"
CONF_HEATING_TYPE = "heating_type"
CONF_VALVE_TYPE = "valve_type"

# Channel, list, index and size of each setting
CHILD_LOCK = (0, 0, 13, 1)
TEMPERATURE_OFFSET = (1, 1, 49, 1)  # In steps of 0.1 degrees, with 128 for none
# With the options in the order of their values
SELECTS = {
    CONF_HEATING_TYPE: (
        (8, 3, 55, 1),
        [
            "Floor heating",
            "Floor heating, low energy",
            "Radiator",
            "Passive convector",
            "Active convector",
        ],
    ),
    CONF_VALVE_TYPE: ((8, 1, 25, 1), ["Normally closed", "Normally open"]),
}

HomematicIPClimate = homematicip_ns.class_(
    "HomematicIPClimate", climate.Climate, cg.Component
)


def _select_schema(options: list[str]) -> cv.Schema:
    return (
        select.select_schema(select.ApplySelect, entity_category=ENTITY_CATEGORY_CONFIG)
        .extend(SETTING_SCHEMA)
        .extend({cv.Required(CONF_INITIAL_OPTION): cv.one_of(*options)})
    )


CONFIG_SCHEMA = (
    climate.climate_schema(HomematicIPClimate)
    .extend(DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
    .extend(
        {
            # Required, as a wrong valve type heats when it should not
            **{
                cv.Required(key): _select_schema(options)
                for key, (_, options) in SELECTS.items()
            },
            cv.Optional(CONF_CHILD_LOCK): switch.switch_schema(
                switch.ApplySwitch,
                default_restore_mode="DISABLED",
                entity_category=ENTITY_CATEGORY_CONFIG,
            ).extend(SETTING_SCHEMA),
            cv.Optional(CONF_TEMPERATURE_OFFSET): number.number_schema(
                number.ApplyNumber,
                device_class=DEVICE_CLASS_TEMPERATURE,
                entity_category=ENTITY_CATEGORY_CONFIG,
                unit_of_measurement=UNIT_CELSIUS,
            ).extend(SETTING_SCHEMA),
        }
    )
)
FINAL_VALIDATE_SCHEMA = cv.All(
    fv.unique_platform_key(
        domain=climate.DOMAIN,
        platform=DOMAIN,
        keys=(CONF_HOMEMATICIP_DEVICE_ID,),
        message="A thermostat can only have one climate entity",
    ),
    final_validate_kind("thermostat"),
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # It keeps its setting itself
    var = await climate.new_climate(config, device, preferences=False)
    await cg.register_component(var, config)
    preferences.reserve_preferences(1, 3, in_flash=True)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))
    # None of these publish, as the thermostat confirms the new value
    if CONF_CHILD_LOCK in config:
        setting = new_setting(config[CONF_CHILD_LOCK], device, *CHILD_LOCK)
        var = await switch.sub_switches(config, parent=setting)(
            CONF_CHILD_LOCK, None, apply="set(state)"
        )
        SETTING_PUBLISHER.add(
            setting, parent_ref(var).publish_state(SETTING_VALUE != 0)
        )
    if CONF_TEMPERATURE_OFFSET in config:
        setting = new_setting(
            config[CONF_TEMPERATURE_OFFSET], device, *TEMPERATURE_OFFSET
        )
        var = await number.sub_numbers(config, parent=setting)(
            CONF_TEMPERATURE_OFFSET,
            None,
            apply="set(128 + lroundf(value * 10))",
            min_value=-3.5,
            max_value=3.5,
            step=0.1,
        )
        SETTING_PUBLISHER.add(
            setting, parent_ref(var).publish_state((SETTING_VALUE - 128) / 10.0)
        )
    # Last, as the device gets these first
    for key, (address, options) in SELECTS.items():
        setting = new_setting(config[key], device, *address)
        cg.add(setting.set_initial(options.index(config[key][CONF_INITIAL_OPTION])))
        var = await select.sub_selects(config, parent=setting)(
            key, None, options=options, apply="set(index)"
        )
        SETTING_PUBLISHER.add(setting, parent_ref(var).publish_state(SETTING_VALUE))
