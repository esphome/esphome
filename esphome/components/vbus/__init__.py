from collections.abc import Awaitable, Callable
from dataclasses import dataclass, field

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
from esphome.components.const import CONF_DESTINATION
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND,
    CONF_DEST,
    CONF_ID,
    CONF_LAMBDA,
    CONF_MODEL,
    CONF_ON_ERROR,
    CONF_ON_RESPONSE,
    CONF_SOURCE,
    CONF_UART_ID,
    CONF_VALUE,
)
from esphome.core import CORE, ID
from esphome.core.config import get_loop_interval
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@ssieb", "@labodj"]
DEPENDENCIES = ["uart"]
DOMAIN = "vbus"
MULTI_CONF = True
FILTER_SOURCE_FILES = filter_source_files_from_defines({"vbus_tx.cpp": "USE_VBUS_TX"})

vbus_ns = cg.esphome_ns.namespace("vbus")
VBus = vbus_ns.class_("VBus", uart.UARTDevice, cg.Component)
VBusTransmitter = vbus_ns.class_("VBusTransmitter", cg.Component)

CONF_VBUS_ID = "vbus_id"
CONF_GRANT_SOURCE = "grant_source"
CONF_ON_DATAGRAM = "on_datagram"
CONF_TRANSMIT = "transmit"
CONF_LEASE_DURATION = "lease_duration"
CONF_VALUE_ID = "value_id"
CONF_EXPECT_REPLY = "expect_reply"


@dataclass
class VBusData:
    """Action users recorded for final configuration validation."""

    tx_actions: list[ID] = field(default_factory=list)


def _get_data() -> VBusData:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = VBusData()
    return CORE.data[DOMAIN]


def validate_address(value: object) -> int:
    address = cv.uint16_t(value)
    if address == 0 or address & 0x8080:
        raise cv.Invalid(
            "A VBus address must be nonzero and have both byte high bits clear"
        )
    return address


def validate_transmit(config: ConfigType) -> ConfigType:
    if config[CONF_SOURCE] == config.get(CONF_GRANT_SOURCE):
        raise cv.Invalid("VBus source and grant source must differ")
    return config


def validate_command(value: object) -> int:
    command = cv.uint16_t(value)
    if command & 0x8080 or command in (0x0500, 0x0600):
        raise cv.Invalid(
            "Command must have both byte high bits clear; bus grants and releases are managed internally"
        )
    return command


TRANSMIT_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(VBusTransmitter),
            cv.Optional(CONF_SOURCE, default=0x0020): validate_address,
            cv.Optional(CONF_GRANT_SOURCE): validate_address,
            cv.Optional(CONF_LEASE_DURATION, default="500ms"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=cv.TimePeriod(milliseconds=200),
                    max=cv.TimePeriod(milliseconds=1000),
                ),
            ),
        }
    ),
    validate_transmit,
)

CONF_DELTASOL_BS_PLUS = "deltasol_bs_plus"
CONF_DELTASOL_BS_2009 = "deltasol_bs_2009"
CONF_DELTASOL_BS2 = "deltasol_bs2"
CONF_DELTASOL_C = "deltasol_c"
CONF_DELTASOL_CS2 = "deltasol_cs2"
CONF_DELTASOL_CS4 = "deltasol_cs4"
CONF_DELTASOL_CS_PLUS = "deltasol_cs_plus"


@dataclass(frozen=True)
class Field:
    """Where a built-in model's entity reads its value in the payload."""

    offset: int
    format: cg.Expression | int  # platform specific: a SensorFormat, or a bit mask
    size: int = 1  # bytes the field takes, to work out the payload size the model needs


@dataclass(frozen=True)
class Model:
    name: str  # shown in the log by dump_config
    source: int  # VBus address the controller sends from


MODELS = {
    CONF_DELTASOL_BS_PLUS: Model("Deltasol BS Plus", 0x4221),
    CONF_DELTASOL_BS_2009: Model("Deltasol BS 2009", 0x427B),
    CONF_DELTASOL_BS2: Model("DeltaSol BS/2 (DrainBack)", 0x4278),
    CONF_DELTASOL_C: Model("Deltasol C", 0x4212),
    CONF_DELTASOL_CS2: Model("Deltasol CS2", 0x1121),
    CONF_DELTASOL_CS4: Model("Deltasol CS4", 0x1122),
    CONF_DELTASOL_CS_PLUS: Model("Deltasol CS Plus", 0x2211),
}

# The hub keeps its listeners in a list sized at build time. Another component's code generation
# registers a VBusListener with `cg.add(vbus.register_listener(hub, listener))`, which reserves its
# slot; calling VBus::register_listener() only from C++ reserves none, and the listener is dropped.
register_listener = cg.slot_list("VBUS_LISTENER_COUNT", "register_listener", DOMAIN)

CONFIG_SCHEMA = uart.UART_DEVICE_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(VBus),
        cv.Optional(CONF_ON_DATAGRAM): automation.validate_automation({}),
        cv.Optional(CONF_TRANSMIT): TRANSMIT_SCHEMA,
    }
)


def final_validate(config: ConfigType) -> None:
    transmit = config.get(CONF_TRANSMIT)
    if transmit is None and config[CONF_ID] in _get_data().tx_actions:
        raise cv.Invalid("VBus actions require transmit to be configured on this hub")
    if transmit is not None:
        uart_id = config[CONF_UART_ID]
        if uart.is_unclocked(uart_id):
            raise cv.Invalid(
                "VBus transmit requires a UART that preserves serial line timing"
            )
        if get_loop_interval().total_milliseconds > 25:
            raise cv.Invalid(
                "VBus transmit requires esphome.loop_interval of at most 25ms"
            )
        uart.claim_exclusive(config, DOMAIN)
        if any(
            hub[CONF_UART_ID] == uart_id and hub[CONF_ID] != config[CONF_ID]
            for hub in fv.full_config.get()[DOMAIN]
        ):
            raise cv.Invalid("VBus transmit requires its own UART")
        rx_config = fv.get_declaring_config(uart_id)
        if (CORE.is_esp8266 and uart.esp8266_logger_shares_port(rx_config)) or (
            CORE.is_libretiny and uart.libretiny_logger_shares_port(rx_config)
        ):
            raise cv.Invalid(
                "Move the serial logger to another port or set its baud_rate to 0"
            )
        # A busy RX line must become visible on the first byte, even without an idle gap.
        if (
            CORE.is_esp32
            and uart.CONF_RX_TIMEOUT in rx_config
            and rx_config.setdefault(uart.CONF_RX_FULL_THRESHOLD, 1) != 1
        ):
            raise cv.Invalid(
                "Set rx_full_threshold to 1 on the VBus UART when using transmit"
            )
    uart.final_validate_device_schema(
        "vbus",
        baud_rate=9600,
        framing=uart.Framing.F_8N1,
        require_rx=transmit is not None,
        require_tx=transmit is not None,
    )(config)


FINAL_VALIDATE_SCHEMA = final_validate


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    if datagram_automations := config.get(CONF_ON_DATAGRAM):
        cg.add_define("USE_VBUS_DATAGRAM")
        for conf in datagram_automations:
            await automation.build_callback_automation(
                var,
                "add_on_datagram_callback",
                [
                    (cg.uint16, "command"),
                    (cg.uint16, "source"),
                    (cg.uint16, "destination"),
                    (cg.uint16, "value_id"),
                    (cg.uint32, "value"),
                ],
                conf,
            )

    if (transmit := config.get(CONF_TRANSMIT)) is not None:
        cg.add_define("USE_VBUS_TX")
        tx = cg.new_Pvariable(transmit[CONF_ID], var)
        await cg.register_component(tx, transmit)
        cg.add(var.set_transmitter(tx))
        cg.add(tx.set_source(transmit[CONF_SOURCE]))
        if CONF_GRANT_SOURCE in transmit:
            cg.add(tx.set_grant_source(transmit[CONF_GRANT_SOURCE]))
        cg.add(tx.set_lease_duration(transmit[CONF_LEASE_DURATION]))
        if config[CONF_ID] in _get_data().tx_actions:
            cg.add_define("USE_VBUS_SEND_ACTION")


def validate_tx_action(config: ConfigType) -> ConfigType:
    _get_data().tx_actions.append(config[CONF_ID])
    return config


TX_ID_SCHEMA = cv.Schema({cv.Required(CONF_ID): cv.use_id(VBus)})

automation.register_apply_condition(
    "vbus.can_request", TX_ID_SCHEMA, "can_request_bus()"
)


def validate_send(config: ConfigType) -> ConfigType:
    if (
        config[CONF_COMMAND] in (0x0200, 0x0300, 0x0400)
        and config[CONF_EXPECT_REPLY] is False
    ):
        raise cv.Invalid(
            "Standard P2 read/write requests require expect_reply to be true"
        )
    return config


SEND_SCHEMA = cv.All(
    TX_ID_SCHEMA.extend(
        {
            cv.Optional(CONF_DESTINATION): cv.templatable(validate_address),
            cv.Optional(CONF_ON_RESPONSE): automation.validate_automation(single=True),
            cv.Optional(CONF_ON_ERROR): automation.validate_automation(single=True),
            cv.Required(CONF_COMMAND): cv.templatable(validate_command),
            cv.Optional(CONF_VALUE_ID, default=0): cv.templatable(cv.uint16_t),
            cv.Optional(CONF_VALUE, default=0): cv.templatable(cv.uint32_t),
            cv.Optional(CONF_EXPECT_REPLY, default=True): cv.templatable(cv.boolean),
        }
    ),
    validate_send,
    validate_tx_action,
)

_build_send_action = automation.apply_action_builder(
    "vbus.send_datagram",
    SEND_SCHEMA,
    automation.ApplyCall(
        "request_datagram({}, {}, {}, {}, {}, {}, {})",
        (
            (CONF_COMMAND, cg.uint16),
            (CONF_VALUE_ID, cg.uint16),
            (CONF_VALUE, cg.uint32),
            (CONF_EXPECT_REPLY, cg.bool_),
            (CONF_DESTINATION, cg.uint16),
            (CONF_ON_RESPONSE, cg.void),
            (CONF_ON_ERROR, cg.void),
        ),
    ),
)


@automation.register_action(
    "vbus.send_datagram", automation.ApplyAction, SEND_SCHEMA, synchronous=True
)
async def send_datagram_to_code(config, action_id, template_arg, args):
    response_args = [
        (cg.uint16, "command"),
        (cg.uint16, "source"),
        (cg.uint16, "value_id"),
        (cg.uint32, "value"),
    ]
    error_args = [(cg.const_char_ptr, "reason")]
    fields = dict(config)
    fields.setdefault(CONF_DESTINATION, cg.RawExpression("std::nullopt"))
    for key, params in ((CONF_ON_RESPONSE, response_args), (CONF_ON_ERROR, error_args)):
        fields[key] = (
            await automation.build_trigger_callback(params, config[key], params)
            if key in config
            else cg.nullptr
        )
    return await _build_send_action(fields, action_id, template_arg, args)


def listener_schema(listener_class: cg.MockObjClass, entries: dict) -> cv.Schema:
    """Schema of one model of an entity platform: its id, the hub and the entities it offers."""
    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(listener_class),
            cv.GenerateID(CONF_VBUS_ID): cv.use_id(VBus),
            **entries,
        }
    )


def custom_schema(
    listener_class: cg.MockObjClass,
    sub_class: cg.MockObjClass,
    list_key: str,
    entity_schema: cv.Schema,
) -> cv.Schema:
    """Schema of the `custom` model: a telegram filter and a list of lambda entities."""
    return listener_schema(
        listener_class,
        {
            cv.Optional(CONF_COMMAND): cv.uint16_t,
            cv.Optional(CONF_SOURCE): cv.uint16_t,
            cv.Optional(CONF_DEST): cv.uint16_t,
            cv.Required(list_key): cv.ensure_list(
                entity_schema.extend(
                    {
                        cv.GenerateID(): cv.declare_id(sub_class),
                        cv.Required(CONF_LAMBDA): cv.lambda_,
                    }
                )
            ),
        },
    )


async def new_listener(config: ConfigType, *args: cg.Expression) -> cg.MockObj:
    """Create a listener, set its telegram filter and register it with its hub."""
    var = cg.new_Pvariable(config[CONF_ID], *args)
    # MODELS holds only the built-in models; the `custom` model takes the else branch.
    if (model := MODELS.get(config[CONF_MODEL])) is not None:
        cg.add(var.set_command(0x0100))
        cg.add(var.set_source(model.source))
        cg.add(var.set_dest(0x0010))
    else:
        cg.add_optional(var.set_command, config.get(CONF_COMMAND))
        cg.add_optional(var.set_source, config.get(CONF_SOURCE))
        cg.add_optional(var.set_dest, config.get(CONF_DEST))
    hub = await cg.get_variable(config[CONF_VBUS_ID])
    cg.add(register_listener(hub, var))
    return var


def payload_size(fields: dict[str, Field]) -> int:
    """The payload size needed to read every field of a model."""
    return max(entry.offset + entry.size for entry in fields.values())


async def new_model_listener(
    config: ConfigType,
    fields: dict[str, Field],
    new_entity: Callable[[ConfigType], Awaitable[cg.MockObj]],
) -> None:
    """Create a built-in model listener with one field per configured entity."""
    model = MODELS[config[CONF_MODEL]]
    var = await new_listener(
        config, cg.LogStringLiteral(model.name), payload_size(fields)
    )
    rows = []
    for key, entry in fields.items():
        if (conf := config.get(key)) is not None:
            entity = await new_entity(conf)
            cg.require_static_address(entity, "to be stored in a VBus field table")
            rows.append(cg.ArrayInitializer(entity, entry.offset, entry.format))
    if rows:
        table = cg.shared_progmem_array(
            "vbus_fields",
            config[CONF_ID].type.struct("Field"),
            cg.ArrayInitializer(*rows, multiline=True),
            constexpr=False,
        )
        cg.add(var.set_fields(table))


async def add_custom_entities(
    var: cg.MockObj,
    confs: list[ConfigType],
    new_entity: Callable[[ConfigType], Awaitable[cg.MockObj]],
    return_type: cg.MockObj,
) -> None:
    """Create the lambda entities of a `custom` model listener."""
    entities = []
    for conf in confs:
        entity = await new_entity(conf)
        lambda_ = await cg.process_lambda(
            conf[CONF_LAMBDA],
            [(cg.std_vector.template(cg.uint8).operator("ref").operator("const"), "x")],
            return_type=return_type,
        )
        cg.add(entity.set_message_parser(lambda_))
        entities.append(entity)
    cg.add(var.set_entities(entities))
