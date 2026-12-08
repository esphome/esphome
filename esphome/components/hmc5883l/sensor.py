from collections.abc import Callable
from typing import Any

import esphome.codegen as cg
from esphome.components import i2c, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_FIELD_STRENGTH_X,
    CONF_FIELD_STRENGTH_Y,
    CONF_FIELD_STRENGTH_Z,
    CONF_HEADING,
    CONF_OVERSAMPLING,
    CONF_RANGE,
    CONF_UPDATE_INTERVAL,
    ICON_SCREEN_ROTATION,
)
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]

hmc5883l_ns = cg.esphome_ns.namespace("hmc5883l")


HMC5883LComponent = hmc5883l_ns.class_(
    "HMC5883LComponent", cg.PollingComponent, i2c.I2CDevice
)

# Register bits for each option
HMC5883LOversamplings = {1: 0b00, 2: 0b01, 4: 0b10, 8: 0b11}

HMC5883LDatarates = {
    0.75: 0b000,
    1.5: 0b001,
    3.0: 0b010,
    7.5: 0b011,
    15: 0b100,
    30: 0b101,
    75: 0b110,
}

HMC5883L_RANGES = {
    88: 0b000,
    130: 0b001,
    190: 0b010,
    250: 0b011,
    400: 0b100,
    470: 0b101,
    560: 0b110,
    810: 0b111,
}

# Datasheet gain for each range in mG per LSB
HMC5883L_MG_PER_LSB = {
    88: 0.73,
    130: 0.92,
    190: 1.22,
    250: 1.52,
    400: 2.27,
    470: 2.56,
    560: 3.03,
    810: 4.35,
}


def validate_enum(
    enum_values: dict[Any, Any], units: str | list[str] | None = None, int: bool = True
) -> Callable[[Any], Any]:
    _units = []
    if units is not None:
        _units = units if isinstance(units, list) else [units]
        _units = [str(x) for x in _units]
    enum_bound = cv.enum(enum_values, int=int)

    def validate_enum_bound(value: Any) -> Any:
        value = cv.string(value)
        for unit in _units:
            if value.endswith(unit):
                value = value[: -len(unit)]
                break
        return enum_bound(value)

    return validate_enum_bound


field_strength_schema = sensor.sensor_schema(
    kind=sensor.MAGNETIC_FIELD, accuracy_decimals=1
)
heading_schema = sensor.sensor_schema(
    kind=sensor.ANGLE, icon=ICON_SCREEN_ROTATION, accuracy_decimals=1
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HMC5883LComponent),
            cv.Optional(CONF_ADDRESS): cv.i2c_address,
            cv.Optional(CONF_OVERSAMPLING, default="1x"): validate_enum(
                HMC5883LOversamplings, units="x"
            ),
            cv.Optional(CONF_RANGE, default="130µT"): validate_enum(
                HMC5883L_RANGES, units=["uT", "µT"]
            ),
            cv.Optional(CONF_FIELD_STRENGTH_X): field_strength_schema,
            cv.Optional(CONF_FIELD_STRENGTH_Y): field_strength_schema,
            cv.Optional(CONF_FIELD_STRENGTH_Z): field_strength_schema,
            cv.Optional(CONF_HEADING): heading_schema,
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x1E))
)


def auto_data_rate(config: ConfigType) -> int:
    interval_msec = config[CONF_UPDATE_INTERVAL].total_milliseconds
    interval_hz = 1000.0 / interval_msec
    for datarate in sorted(HMC5883LDatarates.keys()):
        if float(datarate) >= interval_hz:
            return HMC5883LDatarates[datarate]
    return HMC5883LDatarates[75]


def _registers(config: ConfigType) -> tuple[float, int, int]:
    """µT per LSB, then the CONFIG_A byte (normal measurement mode) and the CONFIG_B byte."""
    config_a = config[CONF_OVERSAMPLING].enum_value << 5 | auto_data_rate(config) << 2
    config_b = config[CONF_RANGE].enum_value << 5
    # 0.1 µT per mG
    return HMC5883L_MG_PER_LSB[config[CONF_RANGE]] * 0.1, config_a, config_b


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config, *_registers(config))
    await sensor.sub_sensors(config, hub=var).each(
        CONF_FIELD_STRENGTH_X,
        CONF_FIELD_STRENGTH_Y,
        CONF_FIELD_STRENGTH_Z,
        CONF_HEADING,
    )
