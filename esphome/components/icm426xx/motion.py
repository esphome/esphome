import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import (
    CONF_ACCELEROMETER_ODR,
    CONF_ACCELEROMETER_RANGE,
    CONF_GYROSCOPE_ODR,
    CONF_GYROSCOPE_RANGE,
)
from esphome.components.motion import motion_schema, new_motion_component
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import ICM426xxComponent, icm426xx_ns

DEPENDENCIES = ["i2c"]

#  Enum proxies (must match the C++ enum values exactly)
ICM426xxAccelRange = icm426xx_ns.enum("ICM426xxAccelRange")
ACCEL_RANGE_OPTIONS = ICM426xxAccelRange.options(
    "2G", "4G", "8G", "16G", prefix="ICM426XX_ACCEL_RANGE_"
)

ICM426xxGyroRange = icm426xx_ns.enum("ICM426xxGyroRange")
GYRO_RANGE_OPTIONS = {
    "125DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_125,
    "250DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_250,
    "500DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_500,
    "1000DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_1000,
    "2000DPS": ICM426xxGyroRange.ICM426XX_GYRO_RANGE_2000,
}

# The accelerometer and the gyroscope use the same data rate codes
ICM426xxODR = icm426xx_ns.enum("ICM426xxODR")
ODR_OPTIONS = {
    "12_5HZ": ICM426xxODR.ICM426XX_ODR_12_5,
    "25HZ": ICM426xxODR.ICM426XX_ODR_25,
    "50HZ": ICM426xxODR.ICM426XX_ODR_50,
    "100HZ": ICM426xxODR.ICM426XX_ODR_100,
    "200HZ": ICM426xxODR.ICM426XX_ODR_200,
    "500HZ": ICM426xxODR.ICM426XX_ODR_500,
    "1000HZ": ICM426xxODR.ICM426XX_ODR_1000,
    "2000HZ": ICM426xxODR.ICM426XX_ODR_2000,
    "4000HZ": ICM426xxODR.ICM426XX_ODR_4000,
    "8000HZ": ICM426xxODR.ICM426XX_ODR_8000,
}

CONFIG_SCHEMA = (
    motion_schema(ICM426xxComponent, has_accel=True, has_gyro=True)
    .extend(
        {
            cv.Optional(CONF_ACCELEROMETER_RANGE, default="4G"): cv.enum(
                ACCEL_RANGE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_ACCELEROMETER_ODR, default="100HZ"): cv.enum(
                ODR_OPTIONS, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_RANGE, default="2000DPS"): cv.enum(
                GYRO_RANGE_OPTIONS, upper=True
            ),
            cv.Optional(CONF_GYROSCOPE_ODR, default="100HZ"): cv.enum(
                ODR_OPTIONS, upper=True
            ),
        }
    )
    .extend(i2c.i2c_device_schema(0x68))
)


async def to_code(config: ConfigType) -> None:
    var = await new_motion_component(config)
    await i2c.register_i2c_device(var, config)
    cg.add(var.set_accel_range(config[CONF_ACCELEROMETER_RANGE]))
    cg.add(var.set_accel_odr(config[CONF_ACCELEROMETER_ODR]))
    cg.add(var.set_gyro_range(config[CONF_GYROSCOPE_RANGE]))
    cg.add(var.set_gyro_odr(config[CONF_GYROSCOPE_ODR]))
