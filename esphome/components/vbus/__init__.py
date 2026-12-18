from dataclasses import dataclass, field

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
from esphome.components.const import CONF_DESTINATION
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND,
    CONF_ID,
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
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"vbus_tx.cpp": "USE_VBUS_TX", "vbus_transactions.cpp": "USE_VBUS_TRANSACTIONS"}
)

vbus_ns = cg.esphome_ns.namespace("vbus")
VBus = vbus_ns.class_("VBus", uart.UARTDevice, cg.Component)
VBusTransmitter = vbus_ns.class_("VBusTransmitter", cg.Component)
VBusTransactions = vbus_ns.class_("VBusTransactions", cg.Component)
TransactionStatus = vbus_ns.enum("TransactionStatus", is_class=True)

CONF_VBUS_ID = "vbus_id"
CONF_GRANT_SOURCE = "grant_source"
CONF_ON_DATAGRAM = "on_datagram"
CONF_TRANSMIT = "transmit"
CONF_LEASE_DURATION = "lease_duration"
CONF_VALUE_ID = "value_id"
CONF_EXPECT_REPLY = "expect_reply"
CONF_TRANSACTIONS = "transactions"
CONF_RESPONSE_TIMEOUT = "response_timeout"
CONF_ON_RESULT = "on_result"


@dataclass
class VBusData:
    """Action users recorded for final configuration validation."""

    transaction_actions: list[ID] = field(default_factory=list)
    write_actions: list[ID] = field(default_factory=list)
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


def validate_write_lease(transmit: ConfigType) -> None:
    reply_ms = transmit[CONF_TRANSACTIONS][CONF_RESPONSE_TIMEOUT].total_milliseconds
    # Contention (100 ms), release margin (90 ms), both replies and the verification send window.
    minimum_ms = 190 + 2 * reply_ms + min(reply_ms, 50)
    if transmit[CONF_LEASE_DURATION].total_milliseconds <= minimum_ms:
        raise cv.Invalid(
            f"VBus lease_duration must exceed {minimum_ms}ms to verify a write with this response_timeout"
        )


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


TRANSACTIONS_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(VBusTransactions),
        cv.Optional(CONF_RESPONSE_TIMEOUT, default="100ms"): cv.All(
            cv.positive_time_period_milliseconds,
            # At 9600 8N1, a 16-byte request and a 16-byte reply take 33.3 ms on the wire.
            cv.Range(
                min=cv.TimePeriod(milliseconds=40), max=cv.TimePeriod(milliseconds=1000)
            ),
        ),
        cv.Optional(CONF_ON_RESULT): automation.validate_automation({}),
    }
)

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
            cv.Optional(CONF_TRANSACTIONS): TRANSACTIONS_SCHEMA,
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

CONFIG_SCHEMA = uart.UART_DEVICE_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(VBus),
        cv.Optional(CONF_ON_DATAGRAM): automation.validate_automation({}),
        cv.Optional(CONF_TRANSMIT): TRANSMIT_SCHEMA,
    }
)


def final_validate(config: ConfigType) -> None:
    transmit = config.get(CONF_TRANSMIT)
    if config[CONF_ID] in _get_data().transaction_actions and (
        transmit is None or CONF_TRANSACTIONS not in transmit
    ):
        raise cv.Invalid("VBus value actions require transmit.transactions on this hub")
    if transmit is None and config[CONF_ID] in _get_data().tx_actions:
        raise cv.Invalid("VBus actions require transmit to be configured on this hub")
    if transmit is not None:
        uart_id = config[CONF_UART_ID]
        if uart.is_unclocked(uart_id):
            raise cv.Invalid(
                "VBus transmit requires a UART that preserves serial line timing"
            )
        loop_ms = get_loop_interval().total_milliseconds
        if loop_ms > 25:
            raise cv.Invalid(
                "VBus transmit requires esphome.loop_interval of at most 25ms"
            )
        if CONF_TRANSACTIONS in transmit:
            # At 9600 8N1 two 16-byte frames take 33.3 ms. Allow one RX polling interval.
            timeout = transmit[CONF_TRANSACTIONS][CONF_RESPONSE_TIMEOUT]
            if timeout.total_milliseconds < 34 + loop_ms:
                raise cv.Invalid(
                    f"VBus response_timeout must be at least {34 + loop_ms}ms with this loop_interval"
                )
            if config[CONF_ID] in _get_data().write_actions:
                validate_write_lease(transmit)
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
        if transactions := transmit.get(CONF_TRANSACTIONS):
            cg.add_define("USE_VBUS_TRANSACTIONS")
            cg.add_define("USE_VBUS_DATAGRAM")
            manager = cg.new_Pvariable(transactions[CONF_ID], var, tx)
            await cg.register_component(manager, transactions)
            cg.add(var.set_transactions(manager))
            if config[CONF_ID] in _get_data().transaction_actions:
                cg.add_define("USE_VBUS_TRANSACTION_ACTION")
                cg.add(manager.enable_standalone())
            cg.add(manager.set_response_timeout(transactions[CONF_RESPONSE_TIMEOUT]))
            for conf in transactions.get(CONF_ON_RESULT, []):
                await automation.build_callback_automation(
                    manager,
                    "add_on_result_callback",
                    [
                        (cg.uint32, "grant_id"),
                        (cg.uint16, "command"),
                        (cg.uint16, "value_id"),
                        (cg.uint32, "value"),
                        (TransactionStatus, "status"),
                    ],
                    conf,
                )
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


def validate_transaction_action(config: ConfigType) -> ConfigType:
    _get_data().transaction_actions.append(config[CONF_ID])
    if CONF_VALUE in config:
        _get_data().write_actions.append(config[CONF_ID])
    return config


VALUE_SCHEMA = TX_ID_SCHEMA.extend(
    {
        cv.Required(CONF_VALUE_ID): cv.templatable(cv.uint16_t),
    }
)

READ_VALUE_SCHEMA = cv.All(VALUE_SCHEMA, validate_transaction_action)
WRITE_VALUE_SCHEMA = cv.All(
    VALUE_SCHEMA.extend(
        {
            cv.Required(CONF_VALUE): cv.templatable(cv.uint32_t),
            cv.Optional(CONF_COMMAND, default=0x0200): cv.templatable(
                cv.one_of(0x0200, 0x0400, int=True)
            ),
        }
    ),
    validate_transaction_action,
)

automation.register_apply_action(
    "vbus.read_value",
    READ_VALUE_SCHEMA,
    automation.ApplyCall("request_read_value({})", ((CONF_VALUE_ID, cg.uint16),)),
)
automation.register_apply_action(
    "vbus.write_value",
    WRITE_VALUE_SCHEMA,
    automation.ApplyCall(
        "request_write_value({}, {}, {})",
        (
            (CONF_VALUE_ID, cg.uint16),
            (CONF_VALUE, cg.uint32),
            (CONF_COMMAND, cg.uint16),
        ),
    ),
)
