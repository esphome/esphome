from dataclasses import dataclass

from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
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
    RSSI,
    STATUS,
    STATUS_PUBLISHER,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

VALUE_TYPE_METER = 9
METER_CHANNEL = 4  # After the one that reports the state


@dataclass(frozen=True, kw_only=True)
class _Reading:
    """A number in the value of the meter, with its bits counted from the start."""

    kind: sensor.SensorKind
    decimals: int
    first_bit: int
    bits: int
    step: float
    is_signed: bool = False
    offset: float = 0


READINGS = {
    CONF_ENERGY: _Reading(
        kind=sensor.ENERGY_WH, decimals=1, first_bit=0, bits=24, step=0.1
    ),
    CONF_POWER: _Reading(
        kind=sensor.POWER, decimals=2, first_bit=24, bits=16, step=0.01
    ),
    CONF_CURRENT: _Reading(
        kind=sensor.CURRENT, decimals=3, first_bit=40, bits=16, step=0.001
    ),
    CONF_VOLTAGE: _Reading(
        kind=sensor.VOLTAGE, decimals=1, first_bit=56, bits=12, step=0.1
    ),
    CONF_FREQUENCY: _Reading(
        kind=sensor.FREQUENCY,
        decimals=2,
        first_bit=68,
        bits=12,
        step=0.01,
        is_signed=True,
        offset=50,
    ),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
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
    cv.has_at_least_one_key(CONF_SIGNAL_STRENGTH, *READINGS),
)


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    sensors = sensor.sub_sensors(config)
    if (var := await sensors(CONF_SIGNAL_STRENGTH, None)) is not None:
        CONTACT_PUBLISHER.add(device, parent_ref(var).publish_state(RSSI))
    channel = cg.RawExpression(f"{device.state_channel()} + {METER_CHANNEL}")
    value = STATUS.find(VALUE_TYPE_METER, channel)
    if any(key in config for key in READINGS):
        cg.add(device.add_status_channel(channel))
    for key, reading in READINGS.items():
        if (var := await sensors(key, None)) is None:
            continue
        STATUS_PUBLISHER.add(
            device,
            homematicip_ns.publish_number(
                parent_ref(var),
                value,
                reading.first_bit,
                reading.bits,
                reading.is_signed,
                reading.step,
                reading.offset,
            ),
        )
