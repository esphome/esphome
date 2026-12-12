"""Beca/Moes BHT-002 thermostat: a Tuya MCU thermostat with a weekly schedule."""

from dataclasses import dataclass, field

import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv
from esphome.core import core_data_accessor

CODEOWNERS = ["@carlosz1986"]
DOMAIN = "beca_bht002"

CONF_BECA_BHT002_ID = "beca_bht002_id"
CONF_SWITCH_BACK_TO_SCHEDULE = "switch_back_to_schedule"

beca_bht002_ns = cg.esphome_ns.namespace(DOMAIN)
BecaBHT002Climate = beca_bht002_ns.class_(
    "BecaBHT002Climate", climate.Climate, cg.Component
)
ScheduleDay = beca_bht002_ns.enum("ScheduleDay", is_class=True)

# Day types the MCU keeps a schedule for, in the order of the raw datapoint
SCHEDULE_DAYS = {
    "workdays": ScheduleDay.SCHEDULE_DAY_WORKDAYS,
    "saturday": ScheduleDay.SCHEDULE_DAY_SATURDAY,
    "sunday": ScheduleDay.SCHEDULE_DAY_SUNDAY,
}
# Periods per day type, and the target temperature range of the thermostat
SCHEDULE_PERIODS = 6
MIN_TEMPERATURE = 5.0
MAX_TEMPERATURE = 35.0


def schedule_schema(day_schema: cv.Schema) -> cv.Schema:
    """A schedule platform: one entry per day type, at least one of them present."""
    return cv.All(
        cv.Schema(
            {
                cv.GenerateID(CONF_BECA_BHT002_ID): cv.use_id(BecaBHT002Climate),
                **{cv.Optional(day): day_schema for day in SCHEDULE_DAYS},
            }
        ),
        cv.has_at_least_one_key(*SCHEDULE_DAYS),
    )


def period_list(schema: cv.Schema) -> cv.Schema:
    """One entity per schedule period, in period order; an empty list has nothing to build."""
    return cv.All(cv.ensure_list(schema), cv.Length(min=1, max=SCHEDULE_PERIODS))


@dataclass
class BecaBHT002Data:
    """Codegen state shared between the climate and its schedule entity platforms."""

    # Temperature step of each thermostat, by its id, for the schedule temperature numbers
    temperature_steps: dict[str, float] = field(default_factory=dict)


get_data = core_data_accessor(DOMAIN, BecaBHT002Data)
