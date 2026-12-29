from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_TEMPERATURE_OFFSET,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    ENTITY_CATEGORY_CONFIG,
    UNIT_CELSIUS,
)
from esphome.types import ConfigType

from . import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    KIND_THERMOSTAT,
    SETTING_PUBLISHER,
    SETTING_VALUE,
    final_validate_kind,
    get_setting,
)

DEPENDENCIES = ["homematicip"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TEMPERATURE_OFFSET): number.number_schema(
            number.ApplyNumber,
            device_class=DEVICE_CLASS_TEMPERATURE_DELTA,
            entity_category=ENTITY_CATEGORY_CONFIG,
            unit_of_measurement=UNIT_CELSIUS,
        ),
    }
).extend(DEVICE_SCHEMA)
FINAL_VALIDATE_SCHEMA = final_validate_kind(KIND_THERMOSTAT)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    setting = get_setting(device, CONF_TEMPERATURE_OFFSET)
    # In steps of 0.1 degrees, with 128 for none. It does not publish, as the device confirms the new value.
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
