import esphome.codegen as cg
from esphome.components import datetime
import esphome.config_validation as cv
from esphome.const import CONF_ENTITY_CATEGORY, CONF_ICON, ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import (
    CONF_BECA_BHT002_ID,
    SCHEDULE_DAYS,
    beca_bht002_ns,
    period_list,
    schedule_schema,
)

ScheduleTime = beca_bht002_ns.class_("ScheduleTime", datetime.TimeEntity)

_SCHEDULE_TIME_SCHEMA = datetime.time_schema(ScheduleTime).extend(
    {
        cv.Optional(CONF_ENTITY_CATEGORY, default=ENTITY_CATEGORY_CONFIG): (
            cv.entity_category
        ),
        cv.Optional(CONF_ICON, default="mdi:clock-start"): cv.icon,
    }
)

CONFIG_SCHEMA = schedule_schema(period_list(_SCHEDULE_TIME_SCHEMA))


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BECA_BHT002_DATETIME")
    hub = await cg.get_variable(config[CONF_BECA_BHT002_ID])
    for key, day in SCHEDULE_DAYS.items():
        for period, conf in enumerate(config.get(key, [])):
            var = await datetime.new_datetime(conf, hub, day, period)
            cg.add(hub.set_schedule_time(day, period, var))
