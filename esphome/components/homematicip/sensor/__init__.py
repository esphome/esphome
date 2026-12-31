from dataclasses import dataclass

from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_BATTERY_VOLTAGE,
    CONF_CURRENT,
    CONF_ENERGY,
    CONF_FREQUENCY,
    CONF_POWER,
    CONF_SIGNAL_STRENGTH,
    CONF_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from .. import (
    CONF_HOMEMATICIP_DEVICE_ID,
    CONTACT_PUBLISHER,
    DEVICE_SCHEMA,
    KIND_CONTACT,
    KIND_RELAY,
    RSSI,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

VALUE_TYPE_BATTERY = 3
VALUE_TYPE_METER = 9
METER_CHANNEL = 4  # After the one that reports the state


@dataclass(frozen=True, kw_only=True)
class _Reading:
    """A number in the value of the meter, with its bits counted from the start."""

    kind: sensor.SensorKind
    decimals: int
    first_bit: int
    bits: int
    exponent_bits: int = 0  # Just before the number
    is_signed: bool = False
    offset: float = 0

    @property
    def step(self) -> float:
        return 10**-self.decimals


READINGS = {
    CONF_ENERGY: _Reading(kind=sensor.ENERGY_WH, decimals=1, first_bit=0, bits=24),
    CONF_POWER: _Reading(
        kind=sensor.POWER, decimals=2, first_bit=26, bits=14, exponent_bits=2
    ),
    CONF_CURRENT: _Reading(kind=sensor.CURRENT, decimals=3, first_bit=40, bits=16),
    CONF_VOLTAGE: _Reading(kind=sensor.VOLTAGE, decimals=1, first_bit=56, bits=12),
    CONF_FREQUENCY: _Reading(
        kind=sensor.FREQUENCY,
        decimals=2,
        first_bit=68,
        bits=12,
        is_signed=True,
        offset=50,
    ),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_BATTERY_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE,
                accuracy_decimals=1,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_SIGNAL_STRENGTH): sensor.sensor_schema(
                kind=sensor.SIGNAL_STRENGTH, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            **{
                cv.Optional(key): sensor.sensor_schema(
                    kind=reading.kind, accuracy_decimals=reading.decimals
                )
                for key, reading in READINGS.items()
            },
        }
    ).extend(DEVICE_SCHEMA),
    cv.has_at_least_one_key(CONF_BATTERY_VOLTAGE, CONF_SIGNAL_STRENGTH, *READINGS),
)


def _final_validate(config: ConfigType) -> None:
    # Every device has a signal strength
    if CONF_BATTERY_VOLTAGE in config:
        final_validate_kind(KIND_CONTACT)(config)
    if any(key in config for key in READINGS):
        final_validate_kind(KIND_RELAY)(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    sensors = sensor.sub_sensors(config)
    await CONTACT_PUBLISHER.publish_children(
        device, sensors, {CONF_SIGNAL_STRENGTH: RSSI}
    )
    if (var := await sensors(CONF_BATTERY_VOLTAGE, None)) is not None:
        STATUS_PUBLISHER.add(
            device,
            homematicip_ns.publish_number(
                parent_ref(var),
                STATUS.find(VALUE_TYPE_BATTERY, 0),
                0,
                8,
                0,
                False,
                0.1,
                0,
            ),
        )
    readings = [
        (var, reading)
        for key, reading in READINGS.items()
        if (var := await sensors(key, None)) is not None
    ]
    if not readings:
        return
    channel = device.state_channel() + METER_CHANNEL
    cg.add(device.add_status_channel(channel))
    value = STATUS.find(VALUE_TYPE_METER, channel)
    for var, reading in readings:
        STATUS_PUBLISHER.add(
            device,
            homematicip_ns.publish_number(
                parent_ref(var),
                value,
                reading.first_bit,
                reading.bits,
                reading.exponent_bits,
                reading.is_signed,
                reading.step,
                reading.offset,
            ),
        )
