from collections.abc import Callable

from esphome import automation, pins
from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import time, uart
from esphome.components.sensor import Sensor
from esphome.components.text_sensor import TextSensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACTION,
    CONF_DAY,
    CONF_HEARTBEAT,
    CONF_ID,
    CONF_ON_ERROR,
    CONF_RX_PIN,
    CONF_SENSOR_DATAPOINT,
    CONF_TIME_ID,
    CONF_UART_ID,
    CONF_UPDATE_INTERVAL,
)
from esphome.core import CORE, ID, AutoLoad, CoroPriority, coroutine_with_priority
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType, TemplateArgsType

CODEOWNERS = ["@dwmw2", "@ssieb"]
DOMAIN = "tuya"


# AutoLoad: another transport pulled in only the base class. None: CI dependency probe.
def AUTO_LOAD(config: ConfigType | AutoLoad | None) -> list[str]:
    if isinstance(config, AutoLoad):
        return []
    return ["uart"]


CONF_IGNORE_MCU_UPDATE_ON_DATAPOINTS = "ignore_mcu_update_on_datapoints"

CONF_ON_DATAPOINT_UPDATE = "on_datapoint_update"
CONF_DATAPOINT_TYPE = "datapoint_type"
CONF_STATUS_PIN = "status_pin"
CONF_FORCE_TIME_SYNC = "force_time_sync"
CONF_WEATHER = "weather"
CONF_ON_WEATHER_REQUEST = "on_weather_request"
CONF_MCU_WATCHDOG = "mcu_watchdog"
CONF_MISSED_HEARTBEATS = "missed_heartbeats"
CONF_RESET_TIME = "reset_time"
CONF_DATAPOINT_ACK = "datapoint_ack"

ACTION_REBOOT = "reboot"
ACTION_RESET = "reset"

tuya_ns = cg.esphome_ns.namespace("tuya")
TuyaDatapointType = tuya_ns.enum("TuyaDatapointType", is_class=True)
Tuya = tuya_ns.class_("Tuya", cg.Component)
TuyaUART = tuya_ns.class_("TuyaUART", Tuya, uart.UARTDevice)

TuyaDatapoint = tuya_ns.struct("TuyaDatapoint")

DPTYPE_ANY = "any"
DPTYPE_RAW = "raw"
DPTYPE_BOOL = "bool"
DPTYPE_INT = "int"
DPTYPE_UINT = "uint"
DPTYPE_STRING = "string"
DPTYPE_ENUM = "enum"
DPTYPE_BITMASK = "bitmask"

# Automation argument type, plus the expected TuyaDatapointType and the field forwarded
DATAPOINT_TYPES = {
    DPTYPE_ANY: (TuyaDatapoint, None, None),
    DPTYPE_RAW: (cg.std_vector.template(cg.uint8), TuyaDatapointType.RAW, "value_raw"),
    DPTYPE_BOOL: (cg.bool_, TuyaDatapointType.BOOLEAN, "value_bool"),
    DPTYPE_INT: (cg.int_, TuyaDatapointType.INTEGER, "value_int"),
    DPTYPE_UINT: (cg.uint32, TuyaDatapointType.INTEGER, "value_uint"),
    DPTYPE_STRING: (cg.std_string, TuyaDatapointType.STRING, "value_string"),
    DPTYPE_ENUM: (cg.uint8, TuyaDatapointType.ENUM, "value_enum"),
    DPTYPE_BITMASK: (cg.uint32, TuyaDatapointType.BITMASK, "value_bitmask"),
}

TuyaSendWeatherAction = tuya_ns.class_("TuyaSendWeatherAction", automation.Action)

# fmt: off
WEATHER_INT_LABELS = {
    "temperature": "w.temp", "temperature_high": "w.thigh", "temperature_low": "w.tlow",
    "feels_like": "w.realFeel", "humidity": "w.humidity", "pressure": "w.pressure",
    "uv_index": "w.uvi", "aqi": "w.aqi", "air_quality_level": "w.qualityLevel",
    "wind_level": "w.windLevel", "pm10": "w.pm10", "pm2_5": "w.pm25", "o3": "w.o3",
    "no2": "w.no2", "co": "w.co", "so2": "w.so2",
}
WEATHER_STRING_LABELS = {
    "condition_code": "w.conditionNum", "condition": "w.condition", "tips": "w.tips",
    "wind_speed": "w.windSpeed", "wind_direction": "w.windDir", "sunrise": "w.sunrise",
    "sunset": "w.sunset", "date": "w.currdate", "rank": "w.rank", "air_quality": "w.quality",
    "area": "c.area", "city": "c.city", "province": "c.province",
}
# fmt: on
WEATHER_LABELS = WEATHER_INT_LABELS | WEATHER_STRING_LABELS
WEATHER_INT_RANGE = cv.int_range(min=-(2**31), max=2**31 - 1)
CONF_FORECAST = "forecast"


def weather_takes_sensor(label: str) -> bool:
    return label == "wind_speed" or label in WEATHER_INT_LABELS


def weather_schema(value: Callable[[str], object], options: dict) -> cv.Schema:
    def labels(prefix: str) -> dict:
        return {
            cv.Optional(label): value(label)
            for label, key in WEATHER_LABELS.items()
            if key.startswith(prefix)
        }

    day = {cv.Required(CONF_DAY): cv.int_range(min=1, max=6), **labels("w.")}
    forecast = cv.ensure_list(cv.Schema(day))
    return cv.Schema({**options, **labels(""), cv.Optional(CONF_FORECAST): forecast})


def weather_values(config: ConfigType) -> list[tuple[str, str, object]]:
    forecast = config.get(CONF_FORECAST, [])
    if len({day[CONF_DAY] for day in forecast}) != len(forecast):
        raise cv.Invalid("a forecast day is given twice", [CONF_FORECAST])
    days = [("", config)] + [(f".{day[CONF_DAY]}", day) for day in forecast]
    return [
        (label, WEATHER_LABELS[label] + suffix, conf[label])
        for suffix, conf in days
        for label in conf
        if label in WEATHER_LABELS
    ]


CONF_TUYA_ID = "tuya_id"

# The hub's dump_config prints each child's dump
DUMP_PUBLISHER = cg.HubFunction("dump", cg.void, [], define="USE_TUYA_DUMP_PUBLISHER")


@coroutine_with_priority(CoroPriority.FINAL)
async def _register_listeners(var: MockObj) -> None:
    cg.add(var.register_listeners())


def register_tuya_child(hub: MockObj, var: MockObj) -> None:
    """Register the datapoint listeners of ``var`` after all other code, so the hub's own listeners come first."""
    CORE.add_job(_register_listeners, var)
    DUMP_PUBLISHER.add(hub, parent_ref(var).dump_child_config())


def _validate_time_options(config: ConfigType) -> ConfigType:
    if config[CONF_FORCE_TIME_SYNC] and CONF_TIME_ID not in config:
        raise cv.Invalid(
            f"{CONF_FORCE_TIME_SYNC} requires {CONF_TIME_ID}",
            path=[CONF_FORCE_TIME_SYNC],
        )
    return config


def _runs_script(node: object) -> bool:
    if isinstance(node, dict):
        return "script.execute" in node or any(_runs_script(v) for v in node.values())
    return isinstance(node, list) and any(_runs_script(v) for v in node)


def validate_weather_sources(config: ConfigType) -> ConfigType:
    if not weather_values(config) and CONF_ON_WEATHER_REQUEST not in config:
        raise cv.Invalid("weather needs at least one entity id or on_weather_request")
    if _runs_script(config.get(CONF_ON_WEATHER_REQUEST)):
        raise cv.Invalid(
            "script.execute is not allowed here: the values must be sent before the automation returns",
            [CONF_ON_WEATHER_REQUEST],
        )
    interval = config[CONF_UPDATE_INTERVAL].total_milliseconds
    if interval != cv.SCHEDULER_DONT_RUN and interval < 60000:
        raise cv.Invalid(
            "update_interval must be at least 1min, or never", [CONF_UPDATE_INTERVAL]
        )
    return config


def _validate_heartbeat(config: ConfigType) -> ConfigType:
    if not config[CONF_HEARTBEAT] and CONF_MCU_WATCHDOG in config:
        raise cv.Invalid(
            f"{CONF_MCU_WATCHDOG} requires {CONF_HEARTBEAT}",
            path=[CONF_MCU_WATCHDOG],
        )
    return config


_MISSED_HEARTBEATS_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MISSED_HEARTBEATS, default=6): cv.int_range(min=1, max=20),
    }
)

# each action accepts only the options it uses
MCU_WATCHDOG_SCHEMA = cv.typed_schema(
    {
        ACTION_REBOOT: _MISSED_HEARTBEATS_SCHEMA,
        ACTION_RESET: _MISSED_HEARTBEATS_SCHEMA.extend(
            {
                cv.Optional(CONF_RESET_TIME, default="500ms"): cv.time_period_range(
                    cv.positive_time_period_milliseconds, min="50ms", max="5s"
                ),
            }
        ),
    },
    key=CONF_ACTION,
    lower=True,
)


TUYA_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_IGNORE_MCU_UPDATE_ON_DATAPOINTS): cv.ensure_list(cv.uint8_t),
        cv.Optional(CONF_ON_DATAPOINT_UPDATE): automation.validate_automation(
            {
                cv.Required(CONF_SENSOR_DATAPOINT): cv.uint8_t,
                cv.Optional(CONF_DATAPOINT_TYPE, default=DPTYPE_ANY): cv.one_of(
                    *DATAPOINT_TYPES, lower=True
                ),
            }
        ),
    }
).extend(cv.COMPONENT_SCHEMA)

UART_SCHEMA = cv.All(
    TUYA_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(TuyaUART),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_FORCE_TIME_SYNC, default=False): cv.boolean,
            cv.Optional(CONF_STATUS_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_HEARTBEAT, default=True): cv.boolean,
            cv.Optional(CONF_DATAPOINT_ACK, default=False): cv.boolean,
            cv.Optional(CONF_MCU_WATCHDOG): MCU_WATCHDOG_SCHEMA,
            cv.Optional(CONF_WEATHER): cv.All(
                weather_schema(
                    lambda label: cv.use_id(
                        Sensor if weather_takes_sensor(label) else TextSensor
                    ),
                    {
                        cv.Optional(
                            CONF_UPDATE_INTERVAL, default="30min"
                        ): cv.update_interval,
                        cv.Optional(
                            CONF_ON_WEATHER_REQUEST
                        ): automation.validate_synchronous_automation(
                            CONF_ON_WEATHER_REQUEST, "the answer to the MCU"
                        ),
                    },
                ),
                validate_weather_sources,
            ),
        }
    ).extend(uart.UART_DEVICE_SCHEMA),
    _validate_time_options,
    _validate_heartbeat,
)


@schema_extractor("schema")
def _validate_config(value: ConfigType | AutoLoad) -> ConfigType | AutoLoad | cv.Schema:
    if value is SCHEMA_EXTRACT:
        # Expose the UART schema to the language-schema dumper
        return UART_SCHEMA
    if isinstance(value, AutoLoad):
        return value
    return UART_SCHEMA(value)


CONFIG_SCHEMA = _validate_config


def _final_validate(config: ConfigType | AutoLoad) -> None:
    if isinstance(config, AutoLoad):
        return
    if config.get(CONF_MCU_WATCHDOG, {}).get(CONF_ACTION) != ACTION_RESET:
        return
    path = [CONF_MCU_WATCHDOG, CONF_ACTION]
    bus = fv.get_declaring_config(config[CONF_UART_ID])
    if str(bus[CONF_ID].type) not in uart.NATIVE_UART_CLASSES:
        raise cv.Invalid(
            f"{CONF_ACTION}: {ACTION_RESET} requires a UART bus of the microcontroller itself",
            path=path,
        )
    uart.claim_exclusive(config, DOMAIN)
    if CONF_RX_PIN not in bus:
        raise cv.Invalid(
            f"{CONF_ACTION}: {ACTION_RESET} requires a UART bus with a {CONF_RX_PIN}",
            path=path,
        )
    uart.validate_tx_break(bus, path, f"{CONF_ACTION}: {ACTION_RESET}")


FINAL_VALIDATE_SCHEMA = _final_validate


async def setup_tuya(var: MockObj, config: ConfigType) -> None:
    """Apply the base-class options; called from a transport's to_code()."""
    for dp in config.get(CONF_IGNORE_MCU_UPDATE_ON_DATAPOINTS, []):
        cg.add(var.add_ignore_mcu_update_on_datapoints(dp))
    for conf in config.get(CONF_ON_DATAPOINT_UPDATE, []):
        type_, expected, field = DATAPOINT_TYPES[conf[CONF_DATAPOINT_TYPE]]
        forward = None
        if expected is not None:
            forward = [getattr(MockObj("x", ".").expect_type(expected), field)]
        callback = await automation.build_trigger_callback(
            [(type_, "x")], conf, params=[(TuyaDatapoint, "x")], forward=forward
        )
        cg.add(var.register_update_trigger(conf[CONF_SENSOR_DATAPOINT], callback))


async def to_code(config: ConfigType | AutoLoad) -> None:
    if isinstance(config, AutoLoad):
        return

    var = await uart.new_uart_component(config)
    if (time_id := config.get(CONF_TIME_ID)) is not None:
        await cg.add_variable(var.set_time_id, time_id)
        if config[CONF_FORCE_TIME_SYNC]:
            cg.add(var.set_force_time_sync(True))
    await cg.add_pin(var.set_status_pin, config.get(CONF_STATUS_PIN))
    if not config[CONF_HEARTBEAT]:
        cg.add(var.set_heartbeat(False))
    if config[CONF_DATAPOINT_ACK]:
        cg.add(var.set_datapoint_ack(True))
    if watchdog := config.get(CONF_MCU_WATCHDOG):
        cg.add_define("USE_TUYA_MCU_WATCHDOG")
        cg.add(var.set_mcu_watchdog(watchdog[CONF_MISSED_HEARTBEATS]))
        if watchdog[CONF_ACTION] == ACTION_RESET:
            cg.add_define("USE_TUYA_MCU_WATCHDOG_RESET")
            uart.request_tx_break()
            cg.add(
                var.set_mcu_watchdog_reset(watchdog[CONF_RESET_TIME].total_milliseconds)
            )
    await setup_tuya(var, config)
    if (weather := config.get(CONF_WEATHER)) is not None:
        cg.add_define("USE_TUYA_WEATHER")
        interval = weather[CONF_UPDATE_INTERVAL].total_milliseconds
        never = interval == cv.SCHEDULER_DONT_RUN
        cg.add(var.set_weather_update_interval(0 if never else interval))
        sources = weather_values(weather)
        sensors = sum(1 for label, _, _ in sources if weather_takes_sensor(label))
        days = max((int(k[-1]) + 1 for _, k, _ in sources if k[-2] == "."), default=0)
        cg.add(var.init_weather_sources(sensors, len(sources) - sensors, days))
        for _, key, source_id in sources:
            cg.add(var.add_weather_source(key, await cg.get_variable(source_id)))
        keys = cg.std_vector.template(cg.std_string).operator("const").operator("ref")
        for conf in weather.get(CONF_ON_WEATHER_REQUEST, []):
            await automation.build_callback_automation(
                var, "add_on_weather_request_callback", [(keys, "x")], conf
            )


def FILTER_SOURCE_FILES() -> list[str]:
    # When only auto-loaded as a base class, the UART implementation is unused
    if isinstance(CORE.config.get(DOMAIN), AutoLoad):
        return ["tuya_uart.cpp", "tuya_uart.h"]
    return []


def validate_send_weather(config: ConfigType) -> ConfigType:
    if not weather_values(config):
        raise cv.Invalid("tuya.send_weather needs at least one value")
    return config


SEND_WEATHER_SCHEMA = cv.All(
    weather_schema(
        lambda label: cv.templatable(
            cv.string if label in WEATHER_STRING_LABELS else WEATHER_INT_RANGE
        ),
        {
            cv.GenerateID(): cv.use_id(TuyaUART),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
        },
    ),
    validate_send_weather,
)


@automation.register_action(
    "tuya.send_weather", TuyaSendWeatherAction, SEND_WEATHER_SCHEMA, synchronous=True
)
async def tuya_send_weather_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    cg.add_define("USE_TUYA_WEATHER")
    parent = await cg.get_variable(config[CONF_ID])
    sources = weather_values(config)
    var = cg.new_Pvariable(action_id, template_arg, parent, len(sources))
    for label, key, value in sources:
        string = label in WEATHER_STRING_LABELS
        if not string or cg.is_template(value):
            type_ = cg.std_string if string else cg.int32
            value = await cg.templatable(value, args, type_)
        cg.add((var.add_string if string else var.add_int)(key, value))
    if error := config.get(CONF_ON_ERROR):
        await automation.build_automation(var.get_error_trigger(), args, error)
    return var
