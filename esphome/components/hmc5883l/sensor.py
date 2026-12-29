from collections.abc import Callable
from typing import Any, NamedTuple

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


class Range(NamedTuple):
    ut: int
    mg_per_lsb: float  # datasheet gain


# Options in register order, so an option's field value is its position
HMC5883L_OVERSAMPLINGS = (1, 2, 4, 8)  # CONFIG_A MA field
HMC5883L_DATA_RATES_HZ = (0.75, 1.5, 3.0, 7.5, 15, 30, 75)  # CONFIG_A DO field
HMC5883L_RANGES = (  # CONFIG_B GN field
    Range(ut=88, mg_per_lsb=0.73),
    Range(ut=130, mg_per_lsb=0.92),
    Range(ut=190, mg_per_lsb=1.22),
    Range(ut=250, mg_per_lsb=1.52),
    Range(ut=400, mg_per_lsb=2.27),
    Range(ut=470, mg_per_lsb=2.56),
    Range(ut=560, mg_per_lsb=3.03),
    Range(ut=810, mg_per_lsb=4.35),
)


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
                {x: bits for bits, x in enumerate(HMC5883L_OVERSAMPLINGS)}, units="x"
            ),
            cv.Optional(CONF_RANGE, default="130µT"): validate_enum(
                {r.ut: bits for bits, r in enumerate(HMC5883L_RANGES)},
                units=["uT", "µT"],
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
    for bits, hz in enumerate(HMC5883L_DATA_RATES_HZ):
        if hz >= interval_hz:
            return bits
    return len(HMC5883L_DATA_RATES_HZ) - 1


def _registers(config: ConfigType) -> tuple[float, int, int]:
    """µT per LSB, then the CONFIG_A byte (normal measurement mode) and the CONFIG_B byte."""
    range_bits = config[CONF_RANGE].enum_value
    config_a = config[CONF_OVERSAMPLING].enum_value << 5 | auto_data_rate(config) << 2
    # 0.1 µT per mG
    return HMC5883L_RANGES[range_bits].mg_per_lsb * 0.1, config_a, range_bits << 5


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config, *_registers(config))
    await sensor.sub_sensors(config, hub=var).each(
        CONF_FIELD_STRENGTH_X,
        CONF_FIELD_STRENGTH_Y,
        CONF_FIELD_STRENGTH_Z,
        CONF_HEADING,
    )
