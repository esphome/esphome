"""Room temperature forecast on tflite_micro_runtime.

Records the room temperature, the thermostat target, the outdoor temperature and the solar
radiation, builds the 30 inputs of the tiny-thermal-model forecast model from 48 hours of
them and the clock, and publishes the forecast. It controls nothing.
"""

from pathlib import Path

import esphome.codegen as cg
from esphome.components import sensor, time
from esphome.components.tflite_micro_runtime import (
    PER_MODEL_SCHEMA,
    TFLiteMicroHelper,
    declare_model,
    final_validate,
)
from esphome.components.tflite_model_io.model_reader import read_model_io
from esphome.components.tflite_model_source import resolve_model_source
from esphome.components.tflite_output_processor import CONF_DECODER_ID
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEVICE_CLASS,
    CONF_HOURS,
    CONF_ID,
    CONF_OUTPUTS,
    CONF_TARGET,
    CONF_TIME_ID,
    CONF_VALUE,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_HOUR,
)
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_forecast"

# The runtime is loaded for the model; only this component appears in the YAML.
AUTO_LOAD = ["sensor", "tflite_micro_runtime"]
DEPENDENCIES = ["time"]
MULTI_CONF = True

CONF_HISTORY_HOURS = "history_hours"
CONF_OUTDOOR = "outdoor"
CONF_REQUIRE_API_CONNECTION = "require_api_connection"
CONF_ROOM = "room"
CONF_RUNTIME_ID = "runtime_id"
CONF_SOLAR = "solar"

VALUE_TEMPERATURE = "temperature"
VALUE_CHANGE = "change"

# Fixed by the model; keep in sync with forecast_history.h.
FEATURE_COUNT = 30
HORIZON_HOURS = (1, 3, 6, 12, 24, 48)

tflite_forecast_ns = cg.esphome_ns.namespace("tflite_forecast")
TFLiteForecast = tflite_forecast_ns.class_("TFLiteForecast", cg.Component)
ForecastDecoder = tflite_forecast_ns.class_("ForecastDecoder")

_OUTPUT_SENSOR_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_CELSIUS,
    accuracy_decimals=2,
    state_class=STATE_CLASS_MEASUREMENT,
).extend(
    {
        cv.Required(CONF_HOURS): cv.one_of(*HORIZON_HOURS, int=True),
        cv.Optional(CONF_VALUE, default=VALUE_TEMPERATURE): cv.one_of(
            VALUE_TEMPERATURE, VALUE_CHANGE, lower=True
        ),
    }
)


def _default_device_class(config: ConfigType) -> ConfigType:
    # A change is a difference of temperatures, which Home Assistant would convert
    # to other units as if it were a temperature.
    if config[CONF_VALUE] == VALUE_TEMPERATURE and CONF_DEVICE_CLASS not in config:
        config[CONF_DEVICE_CLASS] = sensor.validate_device_class(
            DEVICE_CLASS_TEMPERATURE
        )
    return config


# cv.All keeps the sensor schema visible to script/build_language_schema.py.
_OUTPUT_SCHEMA = cv.All(_OUTPUT_SENSOR_SCHEMA, _default_device_class)


def _unique_outputs(outputs: list[ConfigType]) -> list[ConfigType]:
    seen = set()
    for output in outputs:
        key = (output[CONF_HOURS], output[CONF_VALUE])
        if key in seen:
            raise cv.Invalid(f"The {key[1]} in {key[0]} h is listed twice")
        seen.add(key)
    return outputs


CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(TFLiteForecast),
            cv.GenerateID(CONF_RUNTIME_ID): cv.declare_id(TFLiteMicroHelper),
            cv.GenerateID(CONF_DECODER_ID): cv.declare_id(ForecastDecoder),
            cv.GenerateID(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Required(CONF_ROOM): cv.use_id(sensor.Sensor),
            cv.Required(CONF_TARGET): cv.use_id(sensor.Sensor),
            cv.Required(CONF_OUTDOOR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_SOLAR): cv.use_id(sensor.Sensor),
            cv.Required(CONF_OUTPUTS): cv.All(
                cv.ensure_list(_OUTPUT_SCHEMA), cv.Length(min=1), _unique_outputs
            ),
            cv.Optional(CONF_HISTORY_HOURS): sensor.sensor_schema(
                unit_of_measurement=UNIT_HOUR,
                accuracy_decimals=0,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # No default: it would require api for every configuration.
            cv.Optional(CONF_REQUIRE_API_CONNECTION): cv.All(
                cv.requires_component("api"), cv.boolean
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def validate_model_io(model_path: Path) -> None:
    """Reject a model that does not take these features and give these horizons."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    for role, tensors, values in (
        ("input", model_io.inputs, FEATURE_COUNT),
        ("output", model_io.outputs, len(HORIZON_HOURS)),
    ):
        if len(tensors) != 1:
            raise cv.Invalid(
                f"Model '{name}' declares {len(tensors)} {role} tensors; the forecast "
                f"model has one"
            )
        tensor = tensors[0]
        if tensor.type != "float32" or list(tensor.shape) != [1, values]:
            raise cv.Invalid(
                f"Model '{name}' declares the {role} {tensor.type} {list(tensor.shape)}; "
                f"the forecast model has a float32 [1, {values}] {role}"
            )


def _final_validate(config: ConfigType) -> None:
    """Check the model while validating, so a bad one is a config error."""
    final_validate(config)
    validate_model_io(resolve_model_source(config)[0])


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then the component and its sensors."""
    # The model was checked during validation, by _final_validate.
    runtime, _ = await declare_model({**config, CONF_ID: config[CONF_RUNTIME_ID]})
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_runtime(runtime))
    decoder = cg.new_Pvariable(config[CONF_DECODER_ID])
    cg.add(runtime.set_output_decoder(decoder))
    cg.add(var.set_decoder(decoder))
    cg.add(var.set_time(await cg.get_variable(config[CONF_TIME_ID])))
    for key, setter in (
        (CONF_ROOM, var.set_room_sensor),
        (CONF_TARGET, var.set_target_sensor),
        (CONF_OUTDOOR, var.set_outdoor_sensor),
        (CONF_SOLAR, var.set_solar_sensor),
    ):
        cg.add(setter(await cg.get_variable(config[key])))
    if history := config.get(CONF_HISTORY_HOURS):
        cg.add(var.set_history_hours_sensor(await sensor.new_sensor(history)))
    if config.get(CONF_REQUIRE_API_CONNECTION):
        cg.add(var.set_require_api_connection(True))
    cg.add(var.init_outputs(len(config[CONF_OUTPUTS])))
    for output in config[CONF_OUTPUTS]:
        sens = await sensor.new_sensor(output)
        cg.add(
            var.add_output(
                sens,
                HORIZON_HOURS.index(output[CONF_HOURS]),
                output[CONF_VALUE] == VALUE_CHANGE,
            )
        )
