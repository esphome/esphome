from esphome import pins
import esphome.codegen as cg
from esphome.components import climate, time
from esphome.components.tuya import CONF_TUYA_ID, Tuya
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_TIME_ID
from esphome.types import ConfigType

from . import (
    CONF_SWITCH_BACK_TO_SCHEDULE,
    MAX_TEMPERATURE,
    MIN_TEMPERATURE,
    BecaBHT002Climate,
    get_data,
)

DEPENDENCIES = ["tuya"]

CONF_DEADZONE = "deadzone"
CONF_ECO_TEMPERATURE = "eco_temperature"
CONF_HEATING_STATE_PIN = "heating_state_pin"
CONF_SCHEDULE_DATAPOINT = "schedule_datapoint"
CONF_TEMPERATURE_MULTIPLIER = "temperature_multiplier"


def _switch_back_needs_time(config: ConfigType) -> ConfigType:
    if config[CONF_SWITCH_BACK_TO_SCHEDULE] and CONF_TIME_ID not in config:
        raise cv.Invalid(f"{CONF_SWITCH_BACK_TO_SCHEDULE} needs {CONF_TIME_ID}")
    return config


CONFIG_SCHEMA = cv.All(
    climate.climate_schema(BecaBHT002Climate)
    .extend(
        {
            cv.GenerateID(CONF_TUYA_ID): cv.use_id(Tuya),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_SCHEDULE_DATAPOINT, default=101): cv.int_range(6, 255),
            # The MCU sends temperatures, and stores schedule temperatures, as one byte of
            # temperature steps; finer steps than 0.5 °C cannot cover the thermostat's range
            cv.Optional(CONF_TEMPERATURE_MULTIPLIER, default=0.5): cv.one_of(
                0.5, 1.0, float=True
            ),
            cv.Optional(CONF_ECO_TEMPERATURE, default="20°C"): cv.All(
                cv.temperature, cv.float_range(min=MIN_TEMPERATURE, max=MAX_TEMPERATURE)
            ),
            cv.Optional(CONF_DEADZONE, default="1°C"): cv.All(
                cv.temperature_delta, cv.float_range(min=0.5, max=5.0)
            ),
            cv.Optional(CONF_SWITCH_BACK_TO_SCHEDULE, default=False): cv.boolean,
            cv.Optional(CONF_HEATING_STATE_PIN): pins.gpio_input_pin_schema,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _switch_back_needs_time,
)


async def to_code(config: ConfigType) -> None:
    # Recorded before the entity exists, so a platform waiting on its id finds it
    get_data().temperature_steps[config[CONF_ID].id] = config[
        CONF_TEMPERATURE_MULTIPLIER
    ]
    hub = await cg.get_variable(config[CONF_TUYA_ID])
    var = await climate.new_climate(config, hub)
    await cg.register_component(var, config)

    await cg.add_variable(var.set_time, config.get(CONF_TIME_ID))
    await cg.add_pin(var.set_heating_state_pin, config.get(CONF_HEATING_STATE_PIN))
    cg.add(var.set_schedule_datapoint(config[CONF_SCHEDULE_DATAPOINT]))
    cg.add(var.set_temperature_multiplier(config[CONF_TEMPERATURE_MULTIPLIER]))
    cg.add(var.set_eco_temperature(config[CONF_ECO_TEMPERATURE]))
    cg.add(var.set_deadzone(config[CONF_DEADZONE]))
    cg.add(var.set_switch_back_to_schedule(config[CONF_SWITCH_BACK_TO_SCHEDULE]))
