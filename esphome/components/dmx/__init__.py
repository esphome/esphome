import logging

from esphome import pins
import esphome.codegen as cg
from esphome.components import logger, uart
from esphome.components.const import CONF_RTS_PIN
from esphome.components.esp32 import add_idf_component
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MODE,
    CONF_NAME,
    CONF_RX_PIN,
    CONF_TIMEOUT,
    CONF_TX_PIN,
)
import esphome.final_validate as fv

CODEOWNERS = ["@KoenBreeman"]
CONF_UART_NUM = "uart_num"
CONF_DMX_ID = "dmx_id"
CONF_TX_INTERVAL = "tx_interval"
CONF_RDM = "rdm"

DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["uart"]
MULTI_CONF = True
DOMAIN = "dmx"
_LOGGER = logging.getLogger(__name__)

MODE_RX = "rx"
MODE_TX = "tx"

dmx_ns = cg.esphome_ns.namespace("dmx")
DMXComponent = dmx_ns.class_("DMXComponent", cg.Component)
DMXMode = dmx_ns.enum("DMXMode", is_class=True)

FILTER_SOURCE_FILES = filter_source_files_from_defines({"dmx_light.cpp": "USE_LIGHT"})

MODE_TO_ENUM = {
    MODE_RX: DMXMode.DMX_MODE_RX,
    MODE_TX: DMXMode.DMX_MODE_TX,
}

register_channel_sensor = cg.slot_list(
    "DMX_STATIC_SENSOR_COUNT",
    "register_channel_sensor",
    DOMAIN,
)

register_dynamic_channel_sensor = cg.slot_list(
    "DMX_DYNAMIC_SENSOR_COUNT",
    "register_dynamic_channel_sensor",
    DOMAIN,
)

TX_NUMBER_PUBLISHER = cg.HubFunction(
    "tx_number",
    cg.void,
    [(cg.uint8.operator("const").operator("ptr"), "values")],
    define="USE_DMX_TX_NUMBER_PUBLISHER",
)
TX_VALUES = TX_NUMBER_PUBLISHER.param("values")

# Platform domain -> function returning (channel, config_path) claims.
_CHANNEL_CLAIM_EXTRACTORS = {}


def register_channel_claims(domain, extractor):
    """Register a function that extracts DMX channel claims from a platform config."""
    _CHANNEL_CLAIM_EXTRACTORS[domain] = extractor


def _claim_label(domain, entry, path):
    """Describe the entry that owns a claim, e.g. light 'B'."""
    owner = entry
    for key in path[:-1]:
        owner = owner[key]
    return f"{domain} '{owner.get(CONF_NAME) or owner.get(CONF_ID)}'"


def validate_unique_channels(config):
    """Reject DMX channels claimed more than once on the hub of this entry."""
    hub_id = config[CONF_DMX_ID]
    claims = {}

    for domain, extractor in _CHANNEL_CLAIM_EXTRACTORS.items():
        entries = fv.platform_entries(
            domain=domain,
            platform=DOMAIN,
            match={CONF_DMX_ID: hub_id},
        )

        for entry in entries:
            for channel, path in extractor(entry):
                claims.setdefault(channel, []).append((domain, entry, path))

    for channel, claimants in claims.items():
        own = [claim for claim in claimants if claim[1] is config]
        if len(claimants) > 1 and own:
            names = " and ".join(_claim_label(*claim) for claim in claimants)
            raise cv.Invalid(
                f"DMX channel {channel} is used more than once on this hub: {names}",
                own[-1][2],
            )

    return config


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(DMXComponent),
        cv.Required(CONF_TX_PIN): pins.internal_gpio_pin_number,
        cv.Required(CONF_RX_PIN): pins.internal_gpio_input_pin_number,
        cv.Optional(CONF_RTS_PIN): pins.internal_gpio_pin_number,
        cv.Optional(CONF_UART_NUM, default=1): cv.int_range(min=0, max=2),
        cv.Optional(CONF_MODE, default=MODE_RX): cv.one_of(
            MODE_RX, MODE_TX, lower=True
        ),
        cv.Optional(
            CONF_TX_INTERVAL, default="25ms"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_TIMEOUT): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_RDM): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config) -> None:
    full_config = fv.full_config.get()
    uart_num = config[CONF_UART_NUM]

    uart.validate_uart_num(uart_num)

    mode = config[CONF_MODE]
    if mode == MODE_TX and config.get(CONF_RDM, False):
        raise cv.Invalid("RDM is only supported in RX mode", [CONF_RDM])

    if mode == MODE_TX and CONF_RTS_PIN not in config:
        _LOGGER.warning(
            "dmx: transmitter mode without rts_pin — direction is controlled by "
            "the transceiver (OK for M5 Unit DMX; boards with DE/RE should set rts_pin)"
        )

    logger_uart = logger.serial_hardware_uart()
    if logger_uart is not None and logger_uart == f"UART{uart_num}":
        raise cv.Invalid(
            f"uart_num: {uart_num} conflicts with the logger hardware UART. "
            f"Choose a different uart_num, or set logger baud_rate: 0 / "
            f"hardware_uart to a USB option.",
            [CONF_UART_NUM],
        )

    claimed = full_config.data.setdefault("dmx_uart_ports", set())
    if uart_num in claimed:
        raise cv.Invalid(
            f"uart_num: {uart_num} is already used by another dmx instance.",
            [CONF_UART_NUM],
        )
    claimed.add(uart_num)


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_tx_pin(config[CONF_TX_PIN]))
    cg.add(var.set_rx_pin(config[CONF_RX_PIN]))
    cg.add_optional(var.set_rts_pin, config.get(CONF_RTS_PIN))
    cg.add(var.set_uart_num(config[CONF_UART_NUM]))
    cg.add(var.set_mode(MODE_TO_ENUM[config[CONF_MODE]]))
    cg.add(var.set_tx_interval(config[CONF_TX_INTERVAL].total_milliseconds))
    if timeout := config.get(CONF_TIMEOUT):
        cg.add(var.set_rx_timeout(timeout.total_milliseconds))
    cg.add(var.set_rdm_enabled(config.get(CONF_RDM, config[CONF_MODE] == MODE_RX)))

    add_idf_component(
        name="esp_dmx",
        repo="https://github.com/KoenBreeman/esp_dmx.git",
        ref="f8aa2681",
    )
