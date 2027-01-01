from esphome import preferences
import esphome.codegen as cg
from esphome.components import select
import esphome.config_validation as cv
from esphome.const import (
    CONF_NAME,
    CONF_RESTORE_VALUE,
    CONF_VOLTAGE,
    ENTITY_CATEGORY_CONFIG,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_CH224Q_ID, DOMAIN, CH224QComponent, allowed_voltages

DEPENDENCIES = ["ch224q"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CH224Q_ID): cv.use_id(CH224QComponent),
        cv.Required(CONF_VOLTAGE): cv.maybe_simple_value(
            select.select_schema(
                select.ApplySelect, entity_category=ENTITY_CATEGORY_CONFIG
            ).extend({cv.Optional(CONF_RESTORE_VALUE, default=False): cv.boolean}),
            key=CONF_NAME,
        ),
    }
)

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain=select.DOMAIN,
    platform=DOMAIN,
    keys=(CONF_CH224Q_ID,),
    message="Only one CH224Q select is allowed per hub",
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_CH224Q_ID])
    # The option index is the code for the voltage control register
    await select.sub_selects(config, parent=hub)(
        CONF_VOLTAGE,
        hub.set_voltage_select,
        options=[f"{volts}V" for volts in allowed_voltages(config[CONF_CH224Q_ID])],
        apply="request_voltage(index)",
        publish="on_success",
    )
    if config[CONF_VOLTAGE][CONF_RESTORE_VALUE]:
        cg.add_define("USE_CH224Q_PREFERENCES")
        preferences.reserve_preferences(1, 1, in_flash=True)
        cg.add(hub.set_restore_voltage(True))
