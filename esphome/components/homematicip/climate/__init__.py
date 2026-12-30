from esphome import preferences
from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    DEVICE_SCHEMA,
    DOMAIN,
    KIND_THERMOSTAT,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

HomematicIPClimate = homematicip_ns.class_(
    "HomematicIPClimate", climate.Climate, cg.Component
)

CONFIG_SCHEMA = (
    climate.climate_schema(HomematicIPClimate)
    .extend(DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)
FINAL_VALIDATE_SCHEMA = cv.All(
    fv.unique_platform_key(
        domain=climate.DOMAIN,
        platform=DOMAIN,
        keys=(CONF_HOMEMATICIP_DEVICE_ID,),
        message="A thermostat can only have one climate entity",
    ),
    final_validate_kind(KIND_THERMOSTAT),
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # It keeps its setting itself
    var = await climate.new_climate(config, device, preferences=False)
    await cg.register_component(var, config)
    preferences.reserve_preferences(1, 4, in_flash=True)
    STATUS_PUBLISHER.add(device, parent_ref(var).on_status(STATUS))
