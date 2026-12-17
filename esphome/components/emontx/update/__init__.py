import esphome.codegen as cg
from esphome.components import update
import esphome.config_validation as cv
from esphome.const import CONF_SOURCE
from esphome.types import ConfigType

from .. import CONF_EMONTX_ID, EmonTx, emontx_ns

AUTO_LOAD = ["sha256"]
DEPENDENCIES = ["emontx", "http_request"]

CONF_HTTP_REQUEST_ID = "http_request_id"
CONF_BOOTLOADER_TIMEOUT = "bootloader_timeout"

DEFAULT_SOURCE = "https://github.com/openenergymonitor/emon32-fw/releases/latest/download/manifest.json"

http_request_ns = cg.esphome_ns.namespace("http_request")
HttpRequestComponent = http_request_ns.class_("HttpRequestComponent", cg.Component)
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
