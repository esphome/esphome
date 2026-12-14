from esphome import automation, pins
from esphome.automation import parent_ref
import esphome.codegen as cg
from esphome.components import time, uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACTION,
    CONF_HEARTBEAT,
    CONF_ID,
    CONF_PROTOCOL,
    CONF_RX_PIN,
    CONF_SENSOR_DATAPOINT,
    CONF_TIME_ID,
    CONF_UART_ID,
)
from esphome.core import CORE, AutoLoad, CoroPriority, coroutine_with_priority
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

CODEOWNERS = ["@dwmw2", "@ssieb"]
DOMAIN = "tuya"


# AutoLoad: another transport pulled in only the base class. None: CI dependency probe.
def AUTO_LOAD(config: ConfigType | AutoLoad | None) -> list[str]:
    if isinstance(config, AutoLoad):
        return []
    return ["uart"]


CONF_IGNORE_MCU_UPDATE_ON_DATAPOINTS = "ignore_mcu_update_on_datapoints"

CONF_ON_DATAPOINT_UPDATE = "on_datapoint_update"
CONF_ON_MCU_READY = "on_mcu_ready"
CONF_DATAPOINT_TYPE = "datapoint_type"
CONF_STATUS_PIN = "status_pin"
CONF_FORCE_TIME_SYNC = "force_time_sync"
CONF_MCU_WAKE_PIN = "mcu_wake_pin"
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


CONF_TUYA_ID = "tuya_id"
PROTOCOL_LOW_POWER = "low_power"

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
    if config[CONF_PROTOCOL] == PROTOCOL_LOW_POWER:
        # The MCU starts each exchange: the module asks for nothing and acknowledges reports itself
        for key, default in (
            (CONF_FORCE_TIME_SYNC, False),
            (CONF_STATUS_PIN, None),
            (CONF_HEARTBEAT, True),
            (CONF_DATAPOINT_ACK, False),
            (CONF_MCU_WATCHDOG, None),
        ):
            if config.get(key, default) != default:
                raise cv.Invalid(f"{key} is unsupported for low_power", path=[key])
    for key in (CONF_MCU_WAKE_PIN, CONF_ON_MCU_READY):
        if key in config and config[CONF_PROTOCOL] != PROTOCOL_LOW_POWER:
            raise cv.Invalid(f"{key} requires protocol: low_power", path=[key])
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
            cv.Optional(CONF_PROTOCOL, default="standard"): cv.one_of(
                "standard", PROTOCOL_LOW_POWER, lower=True
            ),
            cv.Optional(CONF_MCU_WAKE_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_ON_MCU_READY): automation.validate_automation({}),
            cv.Optional(CONF_TIME_ID): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_FORCE_TIME_SYNC, default=False): cv.boolean,
            cv.Optional(CONF_STATUS_PIN): pins.gpio_output_pin_schema,
            cv.Optional(CONF_HEARTBEAT, default=True): cv.boolean,
            cv.Optional(CONF_DATAPOINT_ACK, default=False): cv.boolean,
            cv.Optional(CONF_MCU_WATCHDOG): MCU_WATCHDOG_SCHEMA,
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
    if config[CONF_PROTOCOL] == PROTOCOL_LOW_POWER:
        # Standard Tuya builds must not carry the low-power driver code or state.
        cg.add_define("USE_TUYA_LOW_POWER")
        cg.add(var.set_low_power())
        await cg.add_pin(var.set_mcu_wake_pin, config.get(CONF_MCU_WAKE_PIN))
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
    for conf in config.get(CONF_ON_MCU_READY, []):
        await automation.build_callback_automation(
            var, "add_on_mcu_ready_callback", [], conf
        )


def FILTER_SOURCE_FILES() -> list[str]:
    # When only auto-loaded as a base class, the UART implementation is unused
    if isinstance(CORE.config.get(DOMAIN), AutoLoad):
        return ["tuya_uart.cpp", "tuya_uart.h"]
    return []
