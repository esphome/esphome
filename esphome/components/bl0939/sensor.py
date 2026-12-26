import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_INTERNAL_TEMPERATURE,
    CONF_LINE_FREQUENCY,
    CONF_MODE,
    CONF_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT_ANGLE,
)
from esphome.types import ConfigType

DEPENDENCIES = ["uart"]

CONF_CURRENT_1 = "current_1"
CONF_CURRENT_2 = "current_2"
CONF_ACTIVE_POWER_1 = "active_power_1"
CONF_ACTIVE_POWER_2 = "active_power_2"
CONF_ENERGY_1 = "energy_1"
CONF_ENERGY_2 = "energy_2"
CONF_ENERGY_TOTAL = "energy_total"
CONF_ANTI_CREEP_THRESHOLD = "anti_creep_threshold"
CONF_PHASE_ANGLE_1 = "phase_angle_1"
CONF_PHASE_ANGLE_2 = "phase_angle_2"
CONF_POWER_FACTOR_1 = "power_factor_1"
CONF_POWER_FACTOR_2 = "power_factor_2"

bl0939_ns = cg.esphome_ns.namespace("bl0939")
BL0939 = bl0939_ns.class_("BL0939", cg.PollingComponent, uart.UARTDevice)
BL0939Mode = bl0939_ns.enum("BL0939Mode", is_class=True)
MODE_OPTIONS = BL0939Mode.options(
    "direct", "current_transformer", prefix="BL0939_MODE_"
)
# Must match the mode_ member initializer in bl0939.h; set_mode() is skipped
# when the config already equals it.
DEFAULT_MODE = "direct"
# Must match the line_frequency_ member initializer in bl0939.h.
DEFAULT_LINE_FREQUENCY = 50

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BL0939),
            cv.Optional(CONF_MODE, default=DEFAULT_MODE): cv.enum(
                MODE_OPTIONS, lower=True
            ),
            cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE, accuracy_decimals=1
            ),
            cv.Optional(CONF_CURRENT_1): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=2
            ),
            cv.Optional(CONF_CURRENT_2): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=2
            ),
            cv.Optional(CONF_ACTIVE_POWER_1): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=0
            ),
            cv.Optional(CONF_ACTIVE_POWER_2): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=0
            ),
            cv.Optional(CONF_ENERGY_1): sensor.sensor_schema(kind=sensor.ENERGY_KWH),
            cv.Optional(CONF_ENERGY_2): sensor.sensor_schema(kind=sensor.ENERGY_KWH),
            cv.Optional(CONF_ENERGY_TOTAL): sensor.sensor_schema(
                kind=sensor.ENERGY_KWH
            ),
            cv.Optional(CONF_INTERNAL_TEMPERATURE): sensor.sensor_schema(
                kind=sensor.TEMPERATURE, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_PHASE_ANGLE_1): sensor.sensor_schema(
                kind=sensor.ANGLE,
                accuracy_decimals=1,
                state_class=STATE_CLASS_MEASUREMENT_ANGLE,
            ),
            cv.Optional(CONF_PHASE_ANGLE_2): sensor.sensor_schema(
                kind=sensor.ANGLE,
                accuracy_decimals=1,
                state_class=STATE_CLASS_MEASUREMENT_ANGLE,
            ),
            cv.Optional(CONF_POWER_FACTOR_1): sensor.sensor_schema(
                kind=sensor.POWER_FACTOR, accuracy_decimals=2
            ),
            cv.Optional(CONF_POWER_FACTOR_2): sensor.sensor_schema(
                kind=sensor.POWER_FACTOR, accuracy_decimals=2
            ),
            cv.Optional(CONF_ANTI_CREEP_THRESHOLD): cv.uint8_t,
            cv.Optional(CONF_LINE_FREQUENCY, default="50Hz"): cv.All(
                cv.frequency, cv.int_, cv.one_of(50, 60)
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(uart.UART_DEVICE_SCHEMA)
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    if (mode := config[CONF_MODE]) != DEFAULT_MODE:
        cg.add(var.set_mode(mode))

    cg.add_optional(var.set_anti_creep_threshold, config.get(CONF_ANTI_CREEP_THRESHOLD))
    if (line_frequency := config[CONF_LINE_FREQUENCY]) != DEFAULT_LINE_FREQUENCY:
        cg.add(var.set_line_frequency(line_frequency))

    await sensor.sub_sensors(config, hub=var).each(
        CONF_VOLTAGE,
        CONF_CURRENT_1,
        CONF_CURRENT_2,
        CONF_ACTIVE_POWER_1,
        CONF_ACTIVE_POWER_2,
        CONF_ENERGY_1,
        CONF_ENERGY_2,
        CONF_ENERGY_TOTAL,
        CONF_INTERNAL_TEMPERATURE,
        CONF_PHASE_ANGLE_1,
        CONF_PHASE_ANGLE_2,
        CONF_POWER_FACTOR_1,
        CONF_POWER_FACTOR_2,
    )
