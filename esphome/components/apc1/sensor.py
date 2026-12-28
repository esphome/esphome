from esphome import automation, pins
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import sensor, uart
from esphome.components.const import CONF_AQI, CONF_ERROR_CODE
import esphome.config_validation as cv
from esphome.const import (
    CONF_ECO2,
    CONF_HUMIDITY,
    CONF_PM_0_3UM,
    CONF_PM_0_5UM,
    CONF_PM_1_0,
    CONF_PM_1_0_STD,
    CONF_PM_1_0UM,
    CONF_PM_2_5,
    CONF_PM_2_5_STD,
    CONF_PM_2_5UM,
    CONF_PM_5_0UM,
    CONF_PM_10_0,
    CONF_PM_10_0_STD,
    CONF_PM_10_0UM,
    CONF_RESET_PIN,
    CONF_TEMPERATURE,
    CONF_TVOC,
    DEVICE_CLASS_AQI,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_CHEMICAL_WEAPON,
    ICON_MOLECULE_CO2,
    ICON_OMEGA,
    STATE_CLASS_MEASUREMENT,
    UNIT_COUNT_DECILITRE,
)
from esphome.types import ConfigType

CODEOWNERS = ["@ademuri"]
DEPENDENCIES = ["uart"]

CONF_SET_PIN = "set_pin"
CONF_RAW_TEMPERATURE = "raw_temperature"
CONF_RAW_HUMIDITY = "raw_humidity"
CONF_RS0 = "rs0"
CONF_RS2 = "rs2"
CONF_RS3 = "rs3"

apc1_ns = cg.esphome_ns.namespace("apc1")
APC1Component = apc1_ns.class_("APC1Component", uart.UARTDevice, cg.Component)


_PM_COUNT_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_COUNT_DECILITRE,
    icon=ICON_CHEMICAL_WEAPON,
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
)
_TEMPERATURE_SCHEMA = sensor.sensor_schema(kind=sensor.TEMPERATURE)
_HUMIDITY_SCHEMA = sensor.sensor_schema(kind=sensor.HUMIDITY)
_RESISTANCE_SCHEMA = sensor.sensor_schema(kind=sensor.RESISTANCE, icon=ICON_OMEGA)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(APC1Component),
            cv.Optional(CONF_PM_1_0): sensor.sensor_schema(kind=sensor.PM1),
            cv.Optional(CONF_PM_2_5): sensor.sensor_schema(kind=sensor.PM25),
            cv.Optional(CONF_PM_10_0): sensor.sensor_schema(kind=sensor.PM10),
            cv.Optional(CONF_PM_1_0_STD): sensor.sensor_schema(kind=sensor.PM1),
            cv.Optional(CONF_PM_2_5_STD): sensor.sensor_schema(kind=sensor.PM25),
            cv.Optional(CONF_PM_10_0_STD): sensor.sensor_schema(kind=sensor.PM10),
            cv.Optional(CONF_PM_0_3UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_PM_0_5UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_PM_1_0UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_PM_2_5UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_PM_5_0UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_PM_10_0UM): _PM_COUNT_SCHEMA,
            cv.Optional(CONF_TVOC): sensor.sensor_schema(kind=sensor.VOC_PPB),
            cv.Optional(CONF_ECO2): sensor.sensor_schema(
                kind=sensor.CARBON_DIOXIDE, icon=ICON_MOLECULE_CO2
            ),
            cv.Optional(CONF_AQI): sensor.sensor_schema(
                icon=ICON_CHEMICAL_WEAPON,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_AQI,
                state_class=STATE_CLASS_MEASUREMENT,
            ),
            cv.Optional(CONF_TEMPERATURE): _TEMPERATURE_SCHEMA,
            cv.Optional(CONF_HUMIDITY): _HUMIDITY_SCHEMA,
            cv.Optional(CONF_RAW_TEMPERATURE): _TEMPERATURE_SCHEMA,
            cv.Optional(CONF_RAW_HUMIDITY): _HUMIDITY_SCHEMA,
            cv.Optional(CONF_RS0): _RESISTANCE_SCHEMA,
            cv.Optional(CONF_RS2): _RESISTANCE_SCHEMA,
            cv.Optional(CONF_RS3): _RESISTANCE_SCHEMA,
            cv.Optional(CONF_ERROR_CODE): sensor.sensor_schema(
                icon="mdi:alert-circle-outline",
                accuracy_decimals=0,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_SET_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_RESET_PIN): pins.gpio_output_pin_schema,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


def final_validate(config: ConfigType) -> None:
    schema = uart.final_validate_device_schema(
        "apc1", baud_rate=9600, require_rx=True, require_tx=True
    )
    schema(config)


FINAL_VALIDATE_SCHEMA = final_validate


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    await sensor.sub_sensors(config, hub=var).each(
        CONF_PM_1_0,
        CONF_PM_2_5,
        CONF_PM_10_0,
        CONF_PM_1_0_STD,
        CONF_PM_2_5_STD,
        CONF_PM_10_0_STD,
        CONF_PM_0_3UM,
        CONF_PM_0_5UM,
        CONF_PM_1_0UM,
        CONF_PM_2_5UM,
        CONF_PM_5_0UM,
        CONF_PM_10_0UM,
        CONF_TVOC,
        CONF_ECO2,
        CONF_AQI,
        CONF_TEMPERATURE,
        CONF_HUMIDITY,
        CONF_RAW_TEMPERATURE,
        CONF_RAW_HUMIDITY,
        CONF_RS0,
        CONF_RS2,
        CONF_RS3,
        CONF_ERROR_CODE,
    )

    await cg.add_pin(var.set_set_pin, config.get(CONF_SET_PIN))
    await cg.add_pin(var.set_reset_pin, config.get(CONF_RESET_PIN))


APC1_ACTION_SCHEMA = maybe_simple_id(
    {
        cv.GenerateID(): cv.use_id(APC1Component),
    }
)


for _name, _call in (
    ("apc1.set_active_mode", "set_active_mode()"),
    ("apc1.set_passive_mode", "set_passive_mode()"),
    ("apc1.request_measurement", "request_measurement()"),
    ("apc1.set_idle_mode", "set_idle_mode()"),
    ("apc1.set_measurement_mode", "set_measurement_mode()"),
):
    automation.register_apply_action(
        _name, APC1_ACTION_SCHEMA, automation.ApplyCall(_call)
    )
