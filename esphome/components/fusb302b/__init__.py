from typing import Any

from esphome import automation, pins
import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import (
    CONF_INTERRUPT_PIN,
    CONF_ON_CONNECT,
    CONF_ON_DISCONNECT,
    CONF_ON_ERROR,
    CONF_VOLTAGE,
)
from esphome.types import ConfigType

CODEOWNERS = ["@remcom"]
DEPENDENCIES = ["i2c"]
DOMAIN = "fusb302b"

CONF_FUSB302B_ID = "fusb302b_id"
CONF_ON_POWER_READY = "on_power_ready"
CONF_ON_REQUEST_FAILED = "on_request_failed"
CONF_ON_SOURCE_CAPABILITIES_CHANGE: str = "on_source_capabilities_change"
CONF_PPS: str = "pps"
CONF_REQUEST_VOLTAGE = "request_voltage"

fusb302b_ns = cg.esphome_ns.namespace("fusb302b")
FUSB302B = fusb302b_ns.class_("FUSB302B", cg.Component, i2c.I2CDevice)

PdState = fusb302b_ns.enum("PdState", is_class=True)

# USB PD fixed supply voltages are 5, 9, 12, 15 and 20 V; the highest one that does not exceed the
# requested voltage is chosen.
validate_voltage = cv.int_range(min=5, max=20)


def validate_pps_voltage(value: Any) -> int | float:
    """A Programmable Power Supply covers a range; this sink asks for it in 0.1 V steps."""
    value = cv.All(cv.voltage, cv.float_range(min=5.0, max=20.0))(value)
    tenths = round(value * 10)
    if abs(value * 10 - tenths) > 1e-6:
        raise cv.Invalid(
            f"{value} V is not possible: use whole volts, or steps of 0.1 V with 'pps: true'"
        )
    # Whole volts such as 9V stay integers, so they also work without PPS
    if tenths % 10 == 0:
        return tenths // 10
    return tenths / 10


def validate_request_voltage(value: Any) -> int | float:
    # Whole volts stay integers, so they validate as before
    try:
        return validate_voltage(value)
    except cv.Invalid:
        return validate_pps_voltage(value)


def _validate_pps(config: ConfigType) -> ConfigType:
    voltage = config[CONF_REQUEST_VOLTAGE]
    if not config[CONF_PPS] and isinstance(voltage, float):
        raise cv.Invalid(
            f"Requesting {voltage} V needs 'pps: true'; without it, give a whole number of volts from 5 to 20",
            path=[CONF_REQUEST_VOLTAGE],
        )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(FUSB302B),
            cv.Required(CONF_INTERRUPT_PIN): pins.internal_gpio_input_pullup_pin_schema,
            cv.Required(CONF_REQUEST_VOLTAGE): validate_request_voltage,
            cv.Optional(CONF_PPS, default=False): cv.boolean,
            cv.Optional(CONF_ON_CONNECT): automation.validate_automation({}),
            cv.Optional(CONF_ON_DISCONNECT): automation.validate_automation({}),
            cv.Optional(CONF_ON_POWER_READY): automation.validate_automation({}),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation({}),
            cv.Optional(CONF_ON_REQUEST_FAILED): automation.validate_automation({}),
            cv.Optional(
                CONF_ON_SOURCE_CAPABILITIES_CHANGE
            ): automation.validate_automation({}),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(i2c.i2c_device_schema(0x22)),
    _validate_pps,
    cv.only_on_esp32,
)

_STATE_PARAMS = [(PdState, "state"), (PdState, "previous")]
_CONNECTED = "fusb302b::is_connected_state"

# Each state trigger fires on the change described by its filter.
_STATE_TRIGGERS = (
    # A source is attached, including after recovering from a communication error.
    (CONF_ON_CONNECT, f"{_CONNECTED}(state) && !{_CONNECTED}(previous)"),
    # The source is removed, or is no longer known to be attached because communication failed.
    (CONF_ON_DISCONNECT, f"!{_CONNECTED}(state) && {_CONNECTED}(previous)"),
    # Negotiation is finished: a new PD contract is in place, or the source does not speak PD.
    (
        CONF_ON_POWER_READY,
        (
            "state == fusb302b::PdState::PD_STATE_EXPLICIT_CONTRACT"
            " || state == fusb302b::PdState::PD_STATE_PD_TIMEOUT"
        ),
    ),
    # Communication with the chip fails.
    (
        CONF_ON_ERROR,
        (
            "state == fusb302b::PdState::PD_STATE_ERROR"
            " && previous != fusb302b::PdState::PD_STATE_ERROR"
        ),
    ),
)

_CALLBACK_AUTOMATIONS = (
    *(
        automation.CallbackAutomation(
            key,
            "add_on_state_callback",
            params=_STATE_PARAMS,
            forward=[],
            when=when,
        )
        for key, when in _STATE_TRIGGERS
    ),
    automation.CallbackAutomation(
        CONF_ON_REQUEST_FAILED, "add_on_request_failed_callback"
    ),
    automation.CallbackAutomation(
        CONF_ON_SOURCE_CAPABILITIES_CHANGE, "add_on_source_capabilities_change_callback"
    ),
)


async def to_code(config: ConfigType) -> None:
    interrupt_pin = await cg.gpio_pin_expression(config[CONF_INTERRUPT_PIN])
    var = await i2c.new_i2c_component(config, interrupt_pin)
    cg.add(var.set_request_voltage(config[CONF_REQUEST_VOLTAGE]))
    if config[CONF_PPS]:
        cg.add(var.set_pps(True))
    if CONF_ON_SOURCE_CAPABILITIES_CHANGE in config:
        cg.add_define("USE_FUSB302B_SOURCE_INFO")

    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)


automation.register_apply_action(
    "fusb302b.request_voltage",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(FUSB302B),
            cv.Required(CONF_VOLTAGE): cv.templatable(validate_request_voltage),
        },
        key=CONF_VOLTAGE,
    ),
    automation.ApplyField(CONF_VOLTAGE, "request_voltage", cg.float_),
)

automation.register_apply_condition(
    "fusb302b.is_connected",
    automation.maybe_simple_id({cv.GenerateID(): cv.use_id(FUSB302B)}),
    "is_connected()",
)
