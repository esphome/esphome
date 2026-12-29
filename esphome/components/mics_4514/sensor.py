import esphome.codegen as cg
from esphome.components import i2c, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_AMMONIA,
    CONF_CARBON_MONOXIDE,
    CONF_ETHANOL,
    CONF_HYDROGEN,
    CONF_ID,
    CONF_METHANE,
    CONF_NITROGEN_DIOXIDE,
    CONF_STORE_BASELINE,
    DEVICE_CLASS_CARBON_MONOXIDE,
    DEVICE_CLASS_EMPTY,
    STATE_CLASS_MEASUREMENT,
    UNIT_PARTS_PER_MILLION,
)
from esphome.helpers import fnv1_hash
from esphome.types import ConfigType

CODEOWNERS = ["@jesserockz"]
DEPENDENCIES = ["i2c"]

CONF_LEARNING_TIME = "learning_time"
CONF_OXIDIZING_RATIO = "oxidizing_ratio"
CONF_REDUCING_RATIO = "reducing_ratio"

mics_4514_ns = cg.esphome_ns.namespace("mics_4514")
MICS4514Component = mics_4514_ns.class_(
    "MICS4514Component", cg.PollingComponent, i2c.I2CDevice
)

SENSORS = {
    CONF_CARBON_MONOXIDE: DEVICE_CLASS_CARBON_MONOXIDE,
    CONF_METHANE: DEVICE_CLASS_EMPTY,
    CONF_ETHANOL: DEVICE_CLASS_EMPTY,
    CONF_HYDROGEN: DEVICE_CLASS_EMPTY,
    CONF_AMMONIA: DEVICE_CLASS_EMPTY,
    CONF_NITROGEN_DIOXIDE: DEVICE_CLASS_EMPTY,
}
RATIO_SENSORS = (CONF_REDUCING_RATIO, CONF_OXIDIZING_RATIO)


def common_sensor_schema(*, device_class: str) -> cv.Schema:
    return sensor.sensor_schema(
        accuracy_decimals=2,
        device_class=device_class,
        state_class=STATE_CLASS_MEASUREMENT,
        unit_of_measurement=UNIT_PARTS_PER_MILLION,
    )


def validate_store_baseline(config: ConfigType) -> ConfigType:
    if config[CONF_STORE_BASELINE] and CONF_LEARNING_TIME not in config:
        raise cv.Invalid(
            f"'{CONF_STORE_BASELINE}' needs '{CONF_LEARNING_TIME}': only a learned baseline is stored",
            [CONF_STORE_BASELINE],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema({cv.GenerateID(): cv.declare_id(MICS4514Component)})
    .extend(
        {
            cv.Optional(sensor_type): common_sensor_schema(device_class=device_class)
            for sensor_type, device_class in SENSORS.items()
        }
        | {
            cv.Optional(CONF_LEARNING_TIME): cv.time_period_range(
                cv.positive_time_period_milliseconds, min="1h", max="7d"
            ),
            cv.Optional(CONF_STORE_BASELINE, default=False): cv.boolean,
            **{
                cv.Optional(sensor_type): sensor.sensor_schema(
                    accuracy_decimals=3, state_class=STATE_CLASS_MEASUREMENT
                )
                for sensor_type in RATIO_SENSORS
            },
        }
    )
    .extend(i2c.i2c_device_schema(0x75))
    .extend(cv.polling_component_schema("60s")),
    validate_store_baseline,
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    if (learning_time := config.get(CONF_LEARNING_TIME)) is not None:
        cg.add_define("USE_MICS_4514_BASELINE")
        cg.add(var.set_learning_time(learning_time.total_milliseconds))
        if config[CONF_STORE_BASELINE]:
            cg.add_define("USE_MICS_4514_PREFERENCES")
            # The version changes when the stored format does, so old data is never loaded
            key = fnv1_hash(f"mics_4514_baseline_v1:{config[CONF_ID].id}")
            cg.add(var.set_preference_key(key))

    await sensor.sub_sensors(config, hub=var).each(*SENSORS, *RATIO_SENSORS)
