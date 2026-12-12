import esphome.codegen as cg
from esphome.components import number
from esphome.const import DEVICE_CLASS_TEMPERATURE, ENTITY_CATEGORY_CONFIG, UNIT_CELSIUS
from esphome.types import ConfigType

from . import (
    CONF_BECA_BHT002_ID,
    MAX_TEMPERATURE,
    MIN_TEMPERATURE,
    SCHEDULE_DAYS,
    beca_bht002_ns,
    get_data,
    period_list,
    schedule_schema,
)

ScheduleTemperature = beca_bht002_ns.class_("ScheduleTemperature", number.Number)

_SCHEDULE_TEMPERATURE_SCHEMA = number.number_schema(
    ScheduleTemperature,
    entity_category=ENTITY_CATEGORY_CONFIG,
    device_class=DEVICE_CLASS_TEMPERATURE,
    unit_of_measurement=UNIT_CELSIUS,
    icon="mdi:thermometer",
)

CONFIG_SCHEMA = schedule_schema(period_list(_SCHEDULE_TEMPERATURE_SCHEMA))


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BECA_BHT002_NUMBER")
    hub_id = config[CONF_BECA_BHT002_ID]
    hub = await cg.get_variable(hub_id)
    step = get_data().temperature_steps[hub_id.id]
    limits = {"min_value": MIN_TEMPERATURE, "max_value": MAX_TEMPERATURE, "step": step}
    for key, day in SCHEDULE_DAYS.items():
        for period, conf in enumerate(config.get(key, [])):
            var = await number.new_number(conf, hub, day, period, **limits)
            cg.add(hub.set_schedule_temperature(day, period, var))
