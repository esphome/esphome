import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_OPTIONS
from esphome.types import ConfigType

from . import (
    CONF_DATAPOINT,
    CONF_FUNCTION_GROUP,
    CONF_FUNCTION_NUMBER,
    CONF_IGNORE_EXTENDED,
    CONF_TOPTRONIC_ID,
    CONF_VALUES,
    TopTronicComponent,
    _request_option,
    _validate_options_values_lengths,
    config_schema_polling,
    register_sensor,
    toptronic,
)

TopTronicTextSensor = toptronic.class_(
    "TopTronicTextSensor",
    text_sensor.TextSensor,
    cg.PollingComponent,
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_TOPTRONIC_ID): cv.use_id(TopTronicComponent),
            cv.Optional(CONF_OPTIONS): cv.All(
                cv.ensure_list(cv.string_strict), cv.Length(min=1)
            ),
            cv.Optional(CONF_VALUES): cv.All(
                cv.ensure_list(cv.uint8_t), cv.Length(min=1)
            ),
        }
    )
    .extend(text_sensor.text_sensor_schema(TopTronicTextSensor))
    .extend(config_schema_polling("30s")),
    # Without both, the sensor publishes a U32 datapoint as exact decimal text
    cv.has_none_or_all_keys(CONF_OPTIONS, CONF_VALUES),
    _validate_options_values_lengths,
)


async def to_code(config: ConfigType) -> None:
    tt = await cg.get_variable(config[CONF_TOPTRONIC_ID])
    sens = await text_sensor.new_text_sensor(config)
    await cg.register_component(sens, config)

    cg.add(sens.set_function_group(config[CONF_FUNCTION_GROUP]))
    cg.add(sens.set_function_number(config[CONF_FUNCTION_NUMBER]))
    cg.add(sens.set_datapoint(config[CONF_DATAPOINT]))
    if config[CONF_IGNORE_EXTENDED]:
        cg.add(sens.set_ignore_extended(True))

    for value, text in zip(
        config.get(CONF_VALUES, []), config.get(CONF_OPTIONS, []), strict=True
    ):
        _request_option(str(sens))
        cg.add(sens.add_option(value, cg.FlashStringLiteral(text)))

    cg.add(register_sensor(tt, sens))
