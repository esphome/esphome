import esphome.codegen as cg
from esphome.components import sensor, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND,
    CONF_CUSTOM,
    CONF_FLOW,
    CONF_POWER,
    CONF_UNIT_OF_MEASUREMENT,
    CONF_VOLUME,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLUME,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CUBIC_METER,
    UNIT_EMPTY,
    UNIT_KELVIN,
    UNIT_LITRE_PER_HOUR,
)
from esphome.types import ConfigType

from . import add_custom_sensor

CODEOWNERS = ["@cfeenstra1024"]
DEPENDENCIES = ["uart"]

kamstrup_kmp_ns = cg.esphome_ns.namespace("kamstrup_kmp")
KamstrupKMPComponent = kamstrup_kmp_ns.class_(
    "KamstrupKMPComponent", cg.PollingComponent, uart.UARTDevice
)

CONF_HEAT_ENERGY = "heat_energy"
CONF_TEMP1 = "temp1"
CONF_TEMP2 = "temp2"
CONF_TEMP_DIFF = "temp_diff"

UNIT_GIGA_JOULE = "GJ"

# Energy units heat energy can be converted to; the C++ side knows the same units by their KMP unit code
HEAT_ENERGY_UNITS = (
    "Wh",
    "kWh",
    "MWh",
    "GWh",
    "J",
    "kJ",
    "MJ",
    "GJ",
    "cal",
    "kcal",
    "Mcal",
    "Gcal",
)


def validate_heat_energy_unit(config: ConfigType) -> ConfigType:
    if config[CONF_UNIT_OF_MEASUREMENT] not in HEAT_ENERGY_UNITS:
        raise cv.Invalid(
            f"Heat energy is converted from the meter's unit, so the unit must be one of "
            f"{', '.join(HEAT_ENERGY_UNITS)}",
            path=[CONF_UNIT_OF_MEASUREMENT],
        )
    return config


# The meter sends the unit of every value; only heat energy is converted to the configured unit
CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(KamstrupKMPComponent),
            cv.Optional(CONF_HEAT_ENERGY): cv.All(
                sensor.sensor_schema(
                    accuracy_decimals=3,
                    device_class=DEVICE_CLASS_ENERGY,
                    state_class=STATE_CLASS_TOTAL_INCREASING,
                    unit_of_measurement=UNIT_GIGA_JOULE,
                ),
                validate_heat_energy_unit,
            ),
            cv.Optional(CONF_POWER): sensor.sensor_schema(kind=sensor.POWER_KW),
            cv.Optional(CONF_TEMP1): sensor.sensor_schema(kind=sensor.TEMPERATURE),
            cv.Optional(CONF_TEMP2): sensor.sensor_schema(kind=sensor.TEMPERATURE),
            cv.Optional(CONF_TEMP_DIFF): sensor.sensor_schema(
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
                unit_of_measurement=UNIT_KELVIN,
            ),
            cv.Optional(CONF_FLOW): sensor.sensor_schema(
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_VOLUME_FLOW_RATE,
                state_class=STATE_CLASS_MEASUREMENT,
                unit_of_measurement=UNIT_LITRE_PER_HOUR,
            ),
            cv.Optional(CONF_VOLUME): sensor.sensor_schema(
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_VOLUME,
                state_class=STATE_CLASS_TOTAL_INCREASING,
                unit_of_measurement=UNIT_CUBIC_METER,
            ),
            cv.Optional(CONF_CUSTOM): cv.ensure_list(
                sensor.sensor_schema(
                    accuracy_decimals=1,
                    device_class=DEVICE_CLASS_EMPTY,
                    state_class=STATE_CLASS_MEASUREMENT,
                    unit_of_measurement=UNIT_EMPTY,
                ).extend({cv.Required(CONF_COMMAND): cv.hex_uint16_t})
            ),
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "kamstrup_kmp",
    baud_rate=1200,
    require_rx=True,
    require_tx=True,
    framing=uart.Framing.F_8N2,
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    # Standard sensors
    await sensor.sub_sensors(config, hub=var).each(
        CONF_HEAT_ENERGY,
        CONF_POWER,
        CONF_TEMP1,
        CONF_TEMP2,
        CONF_TEMP_DIFF,
        CONF_FLOW,
        CONF_VOLUME,
    )

    # Custom sensors
    if CONF_CUSTOM in config:
        for conf in config[CONF_CUSTOM]:
            sens = await sensor.new_sensor(conf)
            cg.add(add_custom_sensor(var, sens, conf[CONF_COMMAND]))
