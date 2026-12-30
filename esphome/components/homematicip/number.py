from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import (
    CONF_TEMPERATURE_OFFSET,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_TEMPERATURE_DELTA,
    ENTITY_CATEGORY_CONFIG,
    UNIT_CELSIUS,
    UNIT_SECOND,
)
from esphome.types import ConfigType

from . import (
    CONF_HOMEMATICIP_DEVICE_ID,
    CONF_RUNNING_TIME_DOWN,
    CONF_RUNNING_TIME_UP,
    DEVICE_SCHEMA,
    KIND_SHUTTER,
    KIND_THERMOSTAT,
    SETTING_PUBLISHER,
    SETTING_VALUE,
    STATUS,
    STATUS_PUBLISHER,
    final_validate_kind,
    get_setting,
    homematicip_ns,
)

DEPENDENCIES = ["homematicip"]

RUNNING_TIMES = (CONF_RUNNING_TIME_DOWN, CONF_RUNNING_TIME_UP)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Optional(CONF_TEMPERATURE_OFFSET): number.number_schema(
                number.ApplyNumber,
                device_class=DEVICE_CLASS_TEMPERATURE_DELTA,
                entity_category=ENTITY_CATEGORY_CONFIG,
                unit_of_measurement=UNIT_CELSIUS,
            ),
            **{
                cv.Optional(key): number.number_schema(
                    number.ApplyNumber,
                    device_class=DEVICE_CLASS_DURATION,
                    entity_category=ENTITY_CATEGORY_CONFIG,
                    unit_of_measurement=UNIT_SECOND,
                )
                for key in RUNNING_TIMES
            },
        }
    ).extend(DEVICE_SCHEMA),
    cv.has_at_least_one_key(CONF_TEMPERATURE_OFFSET, *RUNNING_TIMES),
)


def _final_validate(config: ConfigType) -> None:
    if CONF_TEMPERATURE_OFFSET in config:
        final_validate_kind(KIND_THERMOSTAT)(config)
    if any(key in config for key in RUNNING_TIMES):
        final_validate_kind(KIND_SHUTTER)(config)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    device = await cg.get_variable(config[CONF_HOMEMATICIP_DEVICE_ID])
    # None of them publishes, as the device confirms the new value
    if CONF_TEMPERATURE_OFFSET in config:
        setting = get_setting(device, CONF_TEMPERATURE_OFFSET)
        # In steps of 0.1 degrees, with 128 for none
        var = await number.sub_numbers(config, parent=setting)(
            CONF_TEMPERATURE_OFFSET,
            None,
            apply="set(128 + lroundf(value * 10))",
            min_value=-3.5,
            max_value=3.5,
            step=0.1,
        )
        SETTING_PUBLISHER.add(
            setting, parent_ref(var).publish_state((SETTING_VALUE - 128) / 10.0)
        )
    for key in RUNNING_TIMES:
        if key not in config:
            continue
        # Without an initial value, as the device can measure the times itself
        setting = get_setting(device, key)
        var = await number.sub_numbers(config, parent=setting)(
            key,
            None,
            apply="set_running_time(value)",
            min_value=1,
            max_value=300,
            step=0.1,
        )
        time = homematicip_ns.decode_running_time(SETTING_VALUE)
        SETTING_PUBLISHER.add(setting, parent_ref(var).publish_state(time))
        STATUS_PUBLISHER.add(device, setting.forget_if_calibrated(STATUS))
