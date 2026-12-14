import struct

import esphome.codegen as cg
from esphome.components import i2c, sensirion_common, sensor, text_sensor
from esphome.components.const import CONF_SERIAL_NUMBER
import esphome.config_validation as cv
from esphome.const import (
    CONF_HUMIDITY,
    CONF_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_THERMOMETER,
)
from esphome.types import ConfigType

CODEOWNERS = ["@sjtrny"]
DEPENDENCIES = ["i2c"]


def AUTO_LOAD(config: ConfigType | None) -> list[str]:
    if not config or CONF_SERIAL_NUMBER in config:
        return ["sensirion_common", "text_sensor"]
    return ["sensirion_common"]


sht4x_ns = cg.esphome_ns.namespace("sht4x")

SHT4XComponent = sht4x_ns.class_(
    "SHT4XComponent", cg.PollingComponent, sensirion_common.SensirionI2CDevice
)

CONF_PRECISION = "precision"
# Measurement command per precision
PRECISION_OPTIONS = {"High": 0xFD, "Med": 0xF6, "Low": 0xE0}

CONF_HEATER_POWER = "heater_power"
# Heater command per power: (long pulse, short pulse)
HEATER_POWER_OPTIONS = {"High": (0x39, 0x32), "Med": (0x2F, 0x24), "Low": (0x1E, 0x15)}

CONF_HEATER_TIME = "heater_time"
# Heater pulse length in ms
HEATER_TIME_OPTIONS = {"Long": 1100, "Short": 110}

CONF_HEATER_MAX_DUTY = "heater_max_duty"

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(SHT4XComponent),
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                kind=sensor.TEMPERATURE, icon=ICON_THERMOMETER, accuracy_decimals=2
            ),
            cv.Optional(CONF_HUMIDITY): sensor.sensor_schema(
                kind=sensor.HUMIDITY, accuracy_decimals=2
            ),
            cv.Optional(CONF_SERIAL_NUMBER): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_PRECISION, default="High"): cv.one_of(*PRECISION_OPTIONS),
            cv.Optional(CONF_HEATER_POWER, default="High"): cv.one_of(
                *HEATER_POWER_OPTIONS
            ),
            cv.Optional(CONF_HEATER_TIME, default="Long"): cv.one_of(
                *HEATER_TIME_OPTIONS
            ),
            cv.Optional(CONF_HEATER_MAX_DUTY, default=0.0): cv.float_range(
                min=0.0, max=0.05
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x44))
)


def _f32(value: float) -> float:
    """Round to the nearest C float."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _heater(config: ConfigType) -> tuple[int, int]:
    """Heater interval in ms (0 when the duty is 0, so the heater stays off) and heater command.

    The interval is the pulse length over the duty, divided in float and truncated as the C++ code did.
    """
    duty = _f32(config[CONF_HEATER_MAX_DUTY])
    if duty <= 0:
        return 0, 0
    time = config[CONF_HEATER_TIME]
    long_cmd, short_cmd = HEATER_POWER_OPTIONS[config[CONF_HEATER_POWER]]
    command = long_cmd if time == "Long" else short_cmd
    return int(_f32(HEATER_TIME_OPTIONS[time] / duty)), command


async def to_code(config: ConfigType) -> None:
    heater_interval, heater_command = _heater(config)
    var = await i2c.new_i2c_component(
        config,
        heater_interval,
        PRECISION_OPTIONS[config[CONF_PRECISION]],
        heater_command,
    )

    await sensor.sub_sensors(config, hub=var).each(CONF_TEMPERATURE, CONF_HUMIDITY)

    await text_sensor.sub_text_sensors(config, hub=var)(CONF_SERIAL_NUMBER)
