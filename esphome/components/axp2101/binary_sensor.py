from dataclasses import dataclass

from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_BATTERY_CHARGING,
    DEVICE_CLASS_PLUG,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from . import (
    AXP2101_CHILD_SCHEMA,
    CONF_AXP2101_ID,
    REG_STATUS1,
    REG_STATUS2,
    STATUS,
    STATUS_PUBLISHER,
)

DEPENDENCIES = ["axp2101"]


@dataclass(frozen=True, kw_only=True)
class _StatusBit(cg.RegisterField):
    key: str
    device_class: str = cv.UNDEFINED


_FIELDS = (
    _StatusBit(
        key="battery_present",
        register=REG_STATUS1,
        shift=3,
    ),
    _StatusBit(
        key="vbus_connected",
        register=REG_STATUS1,
        shift=5,
        device_class=DEVICE_CLASS_PLUG,
    ),
    # Direction of the battery current: 0 is standby, 1 is charging, 2 is discharging
    _StatusBit(
        key="charging",
        register=REG_STATUS2,
        shift=5,
        mask=0x03,
        device_class=DEVICE_CLASS_BATTERY_CHARGING,
    ),
)

CONFIG_SCHEMA = cv.All(
    AXP2101_CHILD_SCHEMA.extend(
        {
            cv.Optional(field.key): binary_sensor.binary_sensor_schema(
                device_class=field.device_class,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            )
            for field in _FIELDS
        }
    ),
    cv.has_at_least_one_key(*(field.key for field in _FIELDS)),
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_AXP2101_ID])
    sensors = binary_sensor.sub_binary_sensors(config)
    for field in _FIELDS:
        if (var := await sensors(field.key, None)) is not None:
            STATUS_PUBLISHER.add(
                hub, parent_ref(var).publish_state(field.is_on(STATUS))
            )
