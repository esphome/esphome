"""Beca/Moes BHT-002 thermostat: a Tuya MCU thermostat with a weekly schedule."""

import esphome.codegen as cg
from esphome.components import climate

CODEOWNERS = ["@carlosz1986"]
DOMAIN = "beca_bht002"

CONF_SWITCH_BACK_TO_SCHEDULE = "switch_back_to_schedule"

beca_bht002_ns = cg.esphome_ns.namespace(DOMAIN)
BecaBHT002Climate = beca_bht002_ns.class_(
    "BecaBHT002Climate", climate.Climate, cg.Component
)
# Target temperature range of the thermostat
MIN_TEMPERATURE = 5.0
MAX_TEMPERATURE = 35.0
