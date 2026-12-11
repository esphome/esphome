from collections.abc import Callable
import logging
from typing import Any, NamedTuple

from esphome import pins
import esphome.codegen as cg
from esphome.components import i2c, sensor
from esphome.components.const import CONF_DRDY_PIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DATA_RATE,
    CONF_FIELD_STRENGTH_X,
    CONF_FIELD_STRENGTH_Y,
    CONF_FIELD_STRENGTH_Z,
    CONF_HEADING,
    CONF_OVERSAMPLING,
    CONF_RANGE,
    CONF_TEMPERATURE,
    CONF_UPDATE_INTERVAL,
    ICON_SCREEN_ROTATION,
)
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)


DEPENDENCIES = ["i2c"]

qmc5883l_ns = cg.esphome_ns.namespace("qmc5883l")

QMC5883LComponent = qmc5883l_ns.class_(
    "QMC5883LComponent", cg.PollingComponent, i2c.I2CDevice
)


class Range(NamedTuple):
    ut: int
    mg_per_lsb: float  # datasheet gain


# Options in register order, so an option's field value is its position
QMC5883L_DATA_RATES_HZ = (10, 50, 100, 200)  # CONTROL_1 ODR field
QMC5883L_OVERSAMPLINGS = (512, 256, 128, 64)  # CONTROL_1 OSR field
QMC5883L_RANGES = (  # CONTROL_1 RNG field
    Range(ut=200, mg_per_lsb=0.0833),
    Range(ut=800, mg_per_lsb=0.333),
)


def validate_config(config: ConfigType) -> ConfigType:
    if (
        config[CONF_UPDATE_INTERVAL].total_milliseconds < 15
        and CONF_DRDY_PIN not in config
    ):
        _LOGGER.warning(
            "[qmc5883l] 'update_interval' is less than 15ms and 'drdy_pin' is "
            "not configured, this may result in I2C errors"
        )
    return config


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
temperature_schema = sensor.sensor_schema(kind=sensor.TEMPERATURE)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(QMC5883LComponent),
            cv.Optional(CONF_ADDRESS): cv.i2c_address,
            cv.Optional(CONF_RANGE, default="200µT"): validate_enum(
                {r.ut: bits for bits, r in enumerate(QMC5883L_RANGES)},
                units=["uT", "µT"],
            ),
            cv.Optional(CONF_OVERSAMPLING, default="512x"): validate_enum(
                {x: bits for bits, x in enumerate(QMC5883L_OVERSAMPLINGS)}, units="x"
            ),
            cv.Optional(CONF_FIELD_STRENGTH_X): field_strength_schema,
            cv.Optional(CONF_FIELD_STRENGTH_Y): field_strength_schema,
            cv.Optional(CONF_FIELD_STRENGTH_Z): field_strength_schema,
            cv.Optional(CONF_HEADING): heading_schema,
            cv.Optional(CONF_TEMPERATURE): temperature_schema,
            cv.Optional(CONF_DRDY_PIN): pins.gpio_input_pin_schema,
            cv.Optional(CONF_DATA_RATE, default="200hz"): validate_enum(
                {hz: bits for bits, hz in enumerate(QMC5883L_DATA_RATES_HZ)},
                units=["hz", "Hz"],
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(i2c.i2c_device_schema(0x0D)),
    validate_config,
)


def _registers(config: ConfigType) -> tuple[float, int]:
    """µT per LSB, then the CONTROL_1 byte in continuous mode."""
    range_bits = config[CONF_RANGE].enum_value
    control_1 = (
        config[CONF_OVERSAMPLING].enum_value << 6
        | range_bits << 4
        | config[CONF_DATA_RATE].enum_value << 2
        | 0b01
    )
    # 0.1 µT per mG
    return QMC5883L_RANGES[range_bits].mg_per_lsb * 0.1, control_1


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config, *_registers(config))
    await sensor.sub_sensors(config, hub=var).each(
        CONF_FIELD_STRENGTH_X,
        CONF_FIELD_STRENGTH_Y,
        CONF_FIELD_STRENGTH_Z,
        CONF_HEADING,
        CONF_TEMPERATURE,
    )
    await cg.add_pin(var.set_drdy_pin, config.get(CONF_DRDY_PIN))
