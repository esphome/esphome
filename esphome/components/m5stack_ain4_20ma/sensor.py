from esphome import automation
import esphome.codegen as cg
from esphome.components import i2c, sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_CURRENT,
    CONF_ID,
    DEVICE_CLASS_CURRENT,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_COUNTER,
    STATE_CLASS_MEASUREMENT,
    UNIT_MILLIAMP,
)
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]

CONF_ADC = "adc"
CONF_REFERENCE_CURRENT = "reference_current"

CHANNEL_KEYS = tuple(f"channel_{channel}" for channel in range(4))

m5stack_ain4_20ma_ns = cg.esphome_ns.namespace("m5stack_ain4_20ma")
M5StackAIN420MAComponent = m5stack_ain4_20ma_ns.class_(
    "M5StackAIN420MAComponent", cg.PollingComponent, i2c.I2CDevice
)

CURRENT_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_MILLIAMP,
    accuracy_decimals=2,
    device_class=DEVICE_CLASS_CURRENT,
    state_class=STATE_CLASS_MEASUREMENT,
    icon="mdi:current-dc",
)

ADC_SCHEMA = sensor.sensor_schema(
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    icon=ICON_COUNTER,
)

CHANNEL_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_CURRENT): CURRENT_SCHEMA,
        cv.Optional(CONF_ADC): ADC_SCHEMA,
    }
).add_extra(cv.has_at_least_one_key(CONF_CURRENT, CONF_ADC))


def _validate_channels(config: ConfigType) -> ConfigType:
    if not any(key in config for key in CHANNEL_KEYS):
        raise cv.Invalid(
            "At least one channel must be configured "
            f"({' or '.join(CHANNEL_KEYS)}); the Unit U162 uses channel_0"
        )
    return config


_BASE_SCHEMA = {
    cv.GenerateID(): cv.declare_id(M5StackAIN420MAComponent),
}
for _channel_key in CHANNEL_KEYS:
    _BASE_SCHEMA[cv.Optional(_channel_key)] = CHANNEL_SCHEMA

CONFIG_SCHEMA = cv.All(
    cv.Schema(_BASE_SCHEMA)
    .extend(cv.polling_component_schema("1s"))
    .extend(i2c.i2c_device_schema(0x55)),
    _validate_channels,
)


async def to_code(config: ConfigType) -> None:
    var = await i2c.new_i2c_component(config)

    for channel, key in enumerate(CHANNEL_KEYS):
        channel_config = config.get(key)
        if channel_config is None:
            continue
        for child_key in channel_config:
            child_config = channel_config[child_key]
            if child_key == CONF_CURRENT:
                sens = await sensor.new_sensor(child_config)
                cg.add(var.set_current_sensor(channel, sens))
            elif child_key == CONF_ADC:
                sens = await sensor.new_sensor(child_config)
                cg.add(var.set_adc_sensor(channel, sens))


CALIBRATE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(M5StackAIN420MAComponent),
        cv.Optional(CONF_CHANNEL, default=0): cv.int_range(min=0, max=3),
        cv.Required(CONF_REFERENCE_CURRENT): cv.templatable(
            cv.float_range(min=0.01, max=655.35)
        ),
    }
)

automation.register_apply_action(
    "m5stack_ain4_20ma.calibrate",
    CALIBRATE_SCHEMA,
    automation.ApplyCall(
        "calibrate({}, {})",
        (
            (CONF_CHANNEL, cg.uint8),
            (CONF_REFERENCE_CURRENT, cg.float_),
        ),
    ),
)
