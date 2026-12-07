from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import modbus, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_FREQUENCY,
    CONF_ID,
    DEVICE_CLASS_REACTIVE_ENERGY,
    ICON_CURRENT_AC,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_KILOVOLT_AMPS_HOURS,
    UNIT_KILOVOLT_AMPS_REACTIVE_HOURS,
)
from esphome.types import ConfigType

AUTO_LOAD = ["modbus"]
CODEOWNERS = ["@nuttytree"]

pzem6l24_ns = cg.esphome_ns.namespace("pzem6l24")
PZEM6L24 = pzem6l24_ns.class_(
    "PZEM6L24", cg.PollingComponent, modbus.ModbusClientDevice
)

ResetPhase = pzem6l24_ns.enum("ResetPhase")
RESET_PHASE_OPTIONS = ResetPhase.options(
    "all", "a", "b", "c", "combined", prefix="RESET_PHASE_"
)

# Combined config keys
CONF_TOTAL_ACTIVE_POWER = "total_active_power"
CONF_TOTAL_REACTIVE_POWER = "total_reactive_power"
CONF_TOTAL_APPARENT_POWER = "total_apparent_power"
CONF_TOTAL_POWER_FACTOR = "total_power_factor"
CONF_TOTAL_ACTIVE_ENERGY = "total_active_energy"
CONF_TOTAL_REACTIVE_ENERGY = "total_reactive_energy"
CONF_TOTAL_APPARENT_ENERGY = "total_apparent_energy"
CONF_PHASE = "phase"


_VOLTAGE_SCHEMA = sensor.sensor_schema(kind=sensor.VOLTAGE, accuracy_decimals=1)
_CURRENT_SCHEMA = sensor.sensor_schema(kind=sensor.CURRENT, accuracy_decimals=2)
_ACTIVE_POWER_SCHEMA = sensor.sensor_schema(kind=sensor.POWER, accuracy_decimals=1)
_REACTIVE_POWER_SCHEMA = sensor.sensor_schema(
    kind=sensor.REACTIVE_POWER, accuracy_decimals=1
)
_APPARENT_POWER_SCHEMA = sensor.sensor_schema(
    kind=sensor.APPARENT_POWER, accuracy_decimals=1
)
_POWER_FACTOR_SCHEMA = sensor.sensor_schema(
    kind=sensor.POWER_FACTOR, accuracy_decimals=2
)
_ACTIVE_ENERGY_SCHEMA = sensor.sensor_schema(
    kind=sensor.ENERGY_KWH, accuracy_decimals=1
)
_REACTIVE_ENERGY_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_KILOVOLT_AMPS_REACTIVE_HOURS,
    accuracy_decimals=1,
    device_class=DEVICE_CLASS_REACTIVE_ENERGY,
    state_class=STATE_CLASS_TOTAL_INCREASING,
)
_APPARENT_ENERGY_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_KILOVOLT_AMPS_HOURS,
    accuracy_decimals=1,
    state_class=STATE_CLASS_TOTAL_INCREASING,
)
_FREQUENCY_SCHEMA = sensor.sensor_schema(
    kind=sensor.FREQUENCY, icon=ICON_CURRENT_AC, accuracy_decimals=2
)

# Quantities measured once per phase; the config key is "<name>_<phase>".
_PHASE_QUANTITIES = {
    "voltage": _VOLTAGE_SCHEMA,
    "current": _CURRENT_SCHEMA,
    "active_power": _ACTIVE_POWER_SCHEMA,
    "reactive_power": _REACTIVE_POWER_SCHEMA,
    "apparent_power": _APPARENT_POWER_SCHEMA,
    "power_factor": _POWER_FACTOR_SCHEMA,
    "active_energy": _ACTIVE_ENERGY_SCHEMA,
    "reactive_energy": _REACTIVE_ENERGY_SCHEMA,
    "apparent_energy": _APPARENT_ENERGY_SCHEMA,
}

# Quantities the meter reports once, keyed by config key.
_COMBINED_QUANTITIES = {
    CONF_FREQUENCY: _FREQUENCY_SCHEMA,
    CONF_TOTAL_ACTIVE_POWER: _ACTIVE_POWER_SCHEMA,
    CONF_TOTAL_REACTIVE_POWER: _REACTIVE_POWER_SCHEMA,
    CONF_TOTAL_APPARENT_POWER: _APPARENT_POWER_SCHEMA,
    CONF_TOTAL_POWER_FACTOR: _POWER_FACTOR_SCHEMA,
    CONF_TOTAL_ACTIVE_ENERGY: _ACTIVE_ENERGY_SCHEMA,
    CONF_TOTAL_REACTIVE_ENERGY: _REACTIVE_ENERGY_SCHEMA,
    CONF_TOTAL_APPARENT_ENERGY: _APPARENT_ENERGY_SCHEMA,
}

# Every sensor by config key; each needs its sensors(...) call in to_code
_SENSORS = {
    f"{name}_{phase}": schema
    for name, schema in _PHASE_QUANTITIES.items()
    for phase in "abc"
} | _COMBINED_QUANTITIES

# The meter answers unit addresses 1 to 247; 0 is the Modbus broadcast address and 248 to 255 are reserved.
_ADDRESS_SCHEMA = cv.All(
    cv.hex_uint8_t,
    cv.Range(min=1, max=247, msg="The PZEM-6L24 answers unit addresses 1 to 247 only"),
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PZEM6L24),
            **{cv.Optional(key): schema for key, schema in _SENSORS.items()},
        }
    )
    .extend(cv.polling_component_schema("60s"))
    .extend(modbus.modbus_device_schema(0x01))
    .extend({cv.Optional(CONF_ADDRESS, default=0x01): _ADDRESS_SCHEMA})
)


automation.register_apply_action(
    "pzem6l24.reset_energy",
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(PZEM6L24),
            cv.Optional(CONF_PHASE, default="all"): cv.enum(
                RESET_PHASE_OPTIONS, lower=True
            ),
        }
    ),
    automation.ApplyField(CONF_PHASE, "reset_energy", ResetPhase),
)


FINAL_VALIDATE_SCHEMA = modbus.final_validate_modbus_device("pzem6l24", role="client")


async def to_code(config: ConfigType) -> None:
    var = await modbus.new_modbus_client_component(config)

    await sensor.sub_sensors(config, hub=var).each(
        "voltage_a",
        "voltage_b",
        "voltage_c",
        "current_a",
        "current_b",
        "current_c",
        "active_power_a",
        "active_power_b",
        "active_power_c",
        "reactive_power_a",
        "reactive_power_b",
        "reactive_power_c",
        "apparent_power_a",
        "apparent_power_b",
        "apparent_power_c",
        "power_factor_a",
        "power_factor_b",
        "power_factor_c",
        "active_energy_a",
        "active_energy_b",
        "active_energy_c",
        "reactive_energy_a",
        "reactive_energy_b",
        "reactive_energy_c",
        "apparent_energy_a",
        "apparent_energy_b",
        "apparent_energy_c",
        CONF_FREQUENCY,
        CONF_TOTAL_ACTIVE_POWER,
        CONF_TOTAL_REACTIVE_POWER,
        CONF_TOTAL_APPARENT_POWER,
        CONF_TOTAL_POWER_FACTOR,
        CONF_TOTAL_ACTIVE_ENERGY,
        CONF_TOTAL_REACTIVE_ENERGY,
        CONF_TOTAL_APPARENT_ENERGY,
    )
