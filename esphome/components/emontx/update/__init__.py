import string
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart, update
from esphome.components.const import CONF_SHA256
from esphome.components.http_request import (
    CONF_BUFFER_SIZE_TX,
    CONF_FOLLOW_REDIRECTS,
    CONF_HTTP_REQUEST_ID,
    CONF_REDIRECT_LIMIT,
    DOMAIN as HTTP_REQUEST_DOMAIN,
    HttpRequestComponent,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEBUG,
    CONF_ID,
    CONF_SOURCE,
    CONF_TX_PIN,
    CONF_UART_ID,
    CONF_URL,
)
from esphome.core import ID
from esphome.cpp_generator import MockObj, TemplateArgsType
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import CONF_EMONTX_ID, DOMAIN as EMONTX_DOMAIN, EmonTx, emontx_ns

AUTO_LOAD = ["sha256"]
DEPENDENCIES = ["emontx", "http_request"]

CONF_BOOTLOADER_TIMEOUT = "bootloader_timeout"

DEFAULT_SOURCE = "https://github.com/openenergymonitor/emon32-fw/releases/latest/download/manifest.json"

# GitHub's redirect URL for a release download does not fit in a smaller transmit buffer
MINIMUM_HTTP_BUFFER_SIZE_TX = 2048
# A GitHub release download redirects twice
MINIMUM_HTTP_REDIRECT_LIMIT = 2

EmonTxUpdate = emontx_ns.class_(
    "EmonTxUpdate", update.UpdateEntity, cg.PollingComponent
)

CONFIG_SCHEMA = cv.All(
    update.update_schema(EmonTxUpdate, device_class="firmware")
    .extend(
        {
            cv.GenerateID(CONF_EMONTX_ID): cv.use_id(EmonTx),
            cv.GenerateID(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.Optional(CONF_SOURCE, default=DEFAULT_SOURCE): cv.url,
            cv.Optional(
                CONF_BOOTLOADER_TIMEOUT, default="5s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.polling_component_schema("6h")),
    cv.only_on_esp32,
)


def final_validate(config: ConfigType) -> None:
    full_config = fv.full_config.get()
    emontx_conf = full_config[EMONTX_DOMAIN]
    for uart_conf in full_config[uart.DOMAIN]:
        if uart_conf[CONF_ID] != emontx_conf[CONF_UART_ID]:
            continue
        # The hub only needs RX; entering the bootloader and every SAM-BA command need TX
        if CONF_TX_PIN not in uart_conf:
            raise cv.Invalid(
                "Platform emontx of update requires 'tx_pin' on the UART of the emonTx.",
                path=[CONF_EMONTX_ID],
            )
        # The flash runs on a task, and the UART debugger is only safe on the main loop
        if CONF_DEBUG in uart_conf:
            raise cv.Invalid(
                "Platform emontx of update cannot be used with 'debug' on the UART of the emonTx: "
                "the firmware is flashed from a task, where the UART debugger must not run. "
                "Please remove 'debug' from that uart configuration.",
                path=[CONF_EMONTX_ID],
            )
        break
    else:
        # A USB UART keeps its buffers for the main loop alone
        raise cv.Invalid(
            "Platform emontx of update requires the emonTx on a hardware UART.",
            path=[CONF_EMONTX_ID],
        )

    http_request_conf = full_config[HTTP_REQUEST_DOMAIN]
    current_buffer_size = http_request_conf[CONF_BUFFER_SIZE_TX]
    if current_buffer_size < MINIMUM_HTTP_BUFFER_SIZE_TX:
        raise cv.Invalid(
            f"Platform emontx of update requires http_request to have "
            f"buffer_size_tx of at least {MINIMUM_HTTP_BUFFER_SIZE_TX} bytes "
            f"(currently set to {current_buffer_size} bytes): GitHub's redirect URL "
            f"for a release download does not fit in a smaller transmit buffer. "
            f"Please add 'buffer_size_tx: {MINIMUM_HTTP_BUFFER_SIZE_TX}' to your http_request configuration.",
            path=[CONF_HTTP_REQUEST_ID],
        )
    if not http_request_conf[CONF_FOLLOW_REDIRECTS]:
        raise cv.Invalid(
            "Platform emontx of update requires http_request to have "
            "follow_redirects enabled: a GitHub release download redirects twice. "
            "Please add 'follow_redirects: true' to your http_request configuration.",
            path=[CONF_HTTP_REQUEST_ID],
        )
    current_redirect_limit = http_request_conf[CONF_REDIRECT_LIMIT]
    if current_redirect_limit < MINIMUM_HTTP_REDIRECT_LIMIT:
        raise cv.Invalid(
            f"Platform emontx of update requires http_request to have "
            f"redirect_limit of at least {MINIMUM_HTTP_REDIRECT_LIMIT} "
            f"(currently set to {current_redirect_limit}): a GitHub release download redirects twice. "
            f"Please add 'redirect_limit: {MINIMUM_HTTP_REDIRECT_LIMIT}' to your http_request configuration.",
            path=[CONF_HTTP_REQUEST_ID],
        )


FINAL_VALIDATE_SCHEMA = final_validate


def _validate_sha256(value: Any) -> str:
    value = cv.string_strict(value)
    if len(value) != 64 or any(c not in string.hexdigits for c in value):
        raise cv.Invalid("SHA256 must be 64 hexadecimal characters")
    return value


FlashFirmwareAction = emontx_ns.class_("FlashFirmwareAction", automation.Action)

FLASH_FIRMWARE_ACTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(EmonTxUpdate),
        cv.Required(CONF_URL): cv.templatable(cv.url),
        cv.Optional(CONF_SHA256): cv.templatable(_validate_sha256),
    }
)


@automation.register_action(
    "emontx.flash_firmware",
    FlashFirmwareAction,
    FLASH_FIRMWARE_ACTION_SCHEMA,
    synchronous=True,
)
async def flash_firmware_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: cg.TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg)
    cg.add(var.set_parent(parent))
    cg.add(var.set_url(await cg.templatable(config[CONF_URL], args, cg.std_string)))
    if CONF_SHA256 in config:
        cg.add(
            var.set_sha256(
                await cg.templatable(config[CONF_SHA256], args, cg.std_string)
            )
        )
    return var


async def to_code(config: ConfigType) -> None:
    var = await update.new_update(config)
    await cg.register_component(var, config)
    cg.add(var.set_emontx(await cg.get_variable(config[CONF_EMONTX_ID])))
    http_request = await cg.get_variable(config[CONF_HTTP_REQUEST_ID])
    cg.add(var.set_http_request_parent(http_request))
    cg.add(var.set_source_url(config[CONF_SOURCE]))
    cg.add(var.set_bootloader_timeout(config[CONF_BOOTLOADER_TIMEOUT]))
    cg.add_define("USE_EMONTX_VERSION")
    cg.add_define("USE_EMONTX_VERSION_CALLBACK")
